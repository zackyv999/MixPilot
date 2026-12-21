// Offline test: simulates an FL project with 4 tracks + master and prints MixPilot's report.
#include "../Source/PluginProcessor.h"

static void setParam (MixPilotProcessor& p, const char* id, float plain)
{
    auto* prm = p.apvts.getParameter (id);
    prm->setValueNotifyingHost (prm->convertTo0to1 (plain));
}

static int failures = 0;
static void check (bool ok, const juce::String& what)
{
    std::cout << (ok ? "  ok    " : "  FAIL  ") << what << "\n";
    if (! ok) ++failures;
}

static void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

// Level change (dB) of the mid and side signals when a sine at `hz` with the given L/R gains runs through MonoLows at 120 Hz.
struct MidSide { double mid, side, left, right; };
static MidSide runMonoLows (double hz, float gl, float gr)
{
    const double fs = 48000.0; const int n = 96000;
    juce::AudioBuffer<float> b (2, n);
    for (int i = 0; i < n; ++i)
    {
        const float s = (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / fs);
        b.setSample (0, i, gl * s); b.setSample (1, i, gr * s);
    }
    mp::MonoLows m; m.set (fs, 120.0f); m.process (b);
    double pm = 0, ps = 0, pl = 0, pr = 0;
    for (int i = n / 2; i < n; ++i)
    {
        const double l = b.getSample (0, i), r = b.getSample (1, i);
        pm += 0.25 * (l + r) * (l + r); ps += 0.25 * (l - r) * (l - r); pl += l * l; pr += r * r;
    }
    const double ref = n / 4.0;   // power of a full-scale sine over the measured half
    return { mp::powToDb (pm / ref), mp::powToDb (ps / ref), mp::powToDb (pl / ref), mp::powToDb (pr / ref) };
}

static void testMonoLows()
{
    std::cout << "Mono lows (120 Hz):\n";
    for (double hz : { 30.0, 40.0, 60.0, 80.0, 100.0, 120.0, 160.0, 240.0, 500.0 })
    {
        const double side = runMonoLows (hz, 1.0f, -1.0f).side, mid = runMonoLows (hz, 1.0f, 1.0f).mid;
        const bool ok = side < 0.1 && std::abs (mid) < 0.1 && (hz > 60.0 || side < -20.0) && (hz < 240.0 || side > -1.0);
        check (ok, juce::String (hz, 0) + " Hz: side " + juce::String (side, 1) + " dB, mid " + juce::String (mid, 1) + " dB");
    }
    for (double hz : { 120.0, 160.0, 240.0 })
    {
        const auto r = runMonoLows (hz, 1.0f, 0.0f);   // hard-left sound must not jump to the right
        check (r.left > r.right, juce::String (hz, 0) + " Hz panned left stays left (L " + juce::String (r.left, 1) + ", R " + juce::String (r.right, 1) + " dB)");
    }
}

static double trackGainDb (MixPilotProcessor& p)
{
    juce::AudioBuffer<float> b (2, 512); juce::MidiBuffer midi;
    for (int k = 0; k < 40; ++k)   // long enough for the gain smoothing to settle
    {
        for (int c = 0; c < 2; ++c) for (int i = 0; i < 512; ++i) b.setSample (c, i, 0.5f);
        p.processBlock (b, midi);
    }
    return mp::gainToDb (b.getSample (0, 511) / 0.5f);
}

static void testFixAmount()
{
    std::cout << "Fix amount:\n";
    auto expect = [] (MixPilotProcessor& p, double db, const juce::String& what)
    {
        const double got = trackGainDb (p);
        check (std::abs (got - db) < 0.05, what + ": " + juce::String (got, 2) + " dB (expected " + juce::String (db, 2) + ")");
    };
    juce::MemoryBlock saved;
    {
        MixPilotProcessor track;
        track.prepareToPlay (48000.0, 512);
        {
            MixPilotProcessor master;
            setParam (master, "role", 1);
            mp::Fix f; f.gainDb = -6.0f;
            mp::MixBus::get().slots[(size_t) track.getSlot()].writeFix (f);
            for (float amount : { 0.0f, 50.0f, 100.0f, 25.0f })
            {
                setParam (master, "amount", amount);
                pump (400);
                expect (track, -6.0 * amount / 100.0, "-6 dB fix at " + juce::String (amount, 0) + " %");
            }
        }
        pump (400);
        expect (track, -1.5, "master removed, keeps 25 %");
        track.getStateInformation (saved);
    }
    MixPilotProcessor reloaded;
    reloaded.prepareToPlay (48000.0, 512);
    reloaded.setStateInformation (saved.getData(), (int) saved.getSize());
    expect (reloaded, -1.5, "saved and reloaded, keeps 25 %");
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    testMonoLows();
    testFixAmount();
    std::cout << "\n";
    const double fs = 48000.0; const int bs = 512;
    MixPilotProcessor kick, bass, vox, pad, master;
    setParam (kick, "category", 0); setParam (bass, "category", 3); setParam (vox, "category", 4); setParam (pad, "category", 8);
    kick.setUserName ("Insert 1"); bass.setUserName ("Insert 2"); vox.setUserName ("Insert 3"); pad.setUserName ("Insert 4");
    setParam (master, "role", 1); setParam (master, "genre", 3); // Trap
    MixPilotProcessor* tracks[] = { &kick, &bass, &vox, &pad };
    for (auto* p : tracks) p->prepareToPlay (fs, bs);
    master.prepareToPlay (fs, bs);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (300);

    juce::Random rng (1);
    double phK = 0, phB = 0, phP[4] {}; long n = 0;
    float lpv = 0, hpv = 0;
    auto render = [&] (double seconds, bool print)
    {
        juce::AudioBuffer<float> tb (2, bs), mb (2, bs); juce::MidiBuffer midi;
        const long blocks = (long) (seconds * fs / bs);
        for (long b = 0; b < blocks; ++b)
        {
            mb.clear();
            for (int t = 0; t < 4; ++t)
            {
                for (int i = 0; i < bs; ++i)
                {
                    const double time = (double) (n + i) / fs, beat = std::fmod (time, 0.5);
                    float l = 0, r = 0;
                    if (t == 0) { const double f = 50 + 120 * std::exp (-beat * 40); phK += f / fs; l = r = (float) (0.9 * std::exp (-beat * 9) * std::sin (6.2831853 * phK)); }
                    if (t == 1) { phB += 55.0 / fs; const float s = (float) (0.5 * std::sin (6.2831853 * phB) + 0.15 * std::sin (2 * 6.2831853 * phB));
                                  l = s; r = s * 0.6f + 0.25f * (float) std::sin (6.2831853 * phB * 1.01); }           // bass with stereo low end
                    if (t == 2) { const float w = rng.nextFloat() * 2 - 1; lpv += 0.25f * (w - lpv); hpv = lpv;
                                  l = r = 0.08f * hpv + 0.02f * (float) std::sin (6.2831853 * 40 * time); }      // "vocal" + rumble
                    if (t == 3) { float s = 0; for (int k = 0; k < 4; ++k) { phP[k] += (110.0 * (1 + k * 0.5)) / fs; s += (float) std::sin (6.2831853 * phP[k]); }
                                  l = r = 0.22f * s; }                                                           // loud low-mid pad
                    tb.setSample (0, i, l); tb.setSample (1, i, r);
                }
                tracks[t]->processBlock (tb, midi);
                mb.addFrom (0, 0, tb, 0, 0, bs); mb.addFrom (1, 0, tb, 1, 0, bs);
            }
            master.processBlock (mb, midi);
            n += bs;
            if (b % 200 == 0) juce::MessageManager::getInstance()->runDispatchLoopUntil (120);
        }
        if (print) std::cout << "  out short-term LUFS " << master.outShortLufs.load() << ", GR " << master.getGainReductionDb() << "\n";
    };

    master.startListening();
    render (20.0, false);
    master.stopListening();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (700);
    std::cout << master.getReport().asText ("Trap").toStdString() << "\n";

    master.applyFixes();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
    std::cout << "Fixes:\n";
    for (int i = 0; i < 4; ++i) std::cout << "  " << tracks[i]->getDisplayName() << ": " << mp::MixBus::get().slots[(size_t) tracks[i]->getSlot()].readFix().summary() << "\n";

    std::cout << "Second pass with mastering on:\n";
    master.startListening(); render (20.0, true); master.stopListening();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (700);
    master.applyFixes();
    std::cout << "Third pass:\n";
    master.startListening(); render (20.0, true); master.stopListening();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (700);
    for (auto& a : master.getReport().advice) if (a.slot < 0 && a.severity == 0) { std::cout << a.text << "\n"; break; }
    std::cout << (failures == 0 ? "\nAll checks passed.\n" : "\nSome checks FAILED.\n");
    return failures == 0 ? 0 : 1;
}
