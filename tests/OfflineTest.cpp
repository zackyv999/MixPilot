// Offline test: simulates an FL project with 4 tracks + master and prints MixPilot's report.
#include "../Source/PluginProcessor.h"

static void setParam (MixPilotProcessor& p, const char* id, float plain)
{
    auto* prm = p.apvts.getParameter (id);
    prm->setValueNotifyingHost (prm->convertTo0to1 (plain));
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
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
    return 0;
}
