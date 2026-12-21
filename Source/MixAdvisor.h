#pragma once
// MixPilot - the "brain". Takes what every track and the master heard while
// listening, compares it with the selected genre profile, and produces
// (a) plain-English advice and (b) concrete fixes that can be applied automatically.

#include <map>
#include <vector>
#include "SharedBus.h"
#include "Dsp.h"

namespace mp
{
struct TrackSnapshot
{
    int slot = -1;
    juce::String name;
    Category cat = Category::Other;
    std::array<double, kNumBands> band {};   // time-averaged band power over the listening period
    double total = 0;
    double lufs = -100;                      // gated loudness while the track plays
    float peakDb = -100;
    double lowSideRatio = 0, correlation = 1;
};

struct MixSnapshot
{
    std::array<double, kNumBands> band {};
    bool hasBands = false;
    double lufsIn = -100, lufsOut = -100;
    float peakDb = -100;
    double correlation = 1;
};

struct Advice
{
    int severity = 0;   // 2 = problem, 1 = suggestion, 0 = info
    int slot = -1;      // -1 = mix / master
    juce::String text;
};

struct Report
{
    bool valid = false;
    std::vector<Advice> advice;
    std::map<int, Fix> trackFixes;
    std::array<float, kNumRegions> masterEqDb {};
    std::array<float, kNumRegions> regionDevDb {};
    float masterInGainDb = 0.0f;

    juce::String asText (const juce::String& genre) const
    {
        juce::String s = "MixPilot report (" + genre + ")\n\n";
        for (auto& a : advice)
            s << (a.severity == 2 ? "[!] " : a.severity == 1 ? "[>] " : "[i] ") << a.text << "\n";
        return s;
    }
};

class MixAdvisor
{
public:
    static Report analyse (const GenreProfile& g, std::vector<TrackSnapshot> tracks, const MixSnapshot& mix,
                           float currentMasterGainDb, bool masteringWasOn)
    {
        Report r;
        r.valid = true;
        auto who = [] (const TrackSnapshot& t) { return "\"" + t.name + "\" (" + categoryNames()[(int) t.cat] + ")"; };

        // drop tracks that never played
        tracks.erase (std::remove_if (tracks.begin(), tracks.end(), [] (const TrackSnapshot& t) { return t.total <= 0 || t.lufs < -69; }),
                      tracks.end());
        for (auto& t : tracks) r.trackFixes[t.slot] = Fix {};

        if (tracks.empty() && ! mix.hasBands)
        {
            r.advice.push_back ({ 2, -1, "Nothing was heard. Press Listen, then play your song (ideally the whole thing, or at least the loudest section)." });
            return r;
        }

        checkMasking (g, tracks, r, who);
        checkBalance (g, tracks, r, who);
        checkPerTrack (g, tracks, r, who);
        checkTonal (g, tracks, mix, r, who);
        checkLoudness (g, mix, r, currentMasterGainDb, masteringWasOn);

        if (tracks.empty())
            r.advice.push_back ({ 0, -1, "Tip: put MixPilot (Role = Track) on your mixer inserts to get per-track advice and automatic fixes." });

        std::stable_sort (r.advice.begin(), r.advice.end(), [] (const Advice& a, const Advice& b) { return a.severity > b.severity; });
        return r;
    }

private:
    template <typename WhoFn>
    static void checkMasking (const GenreProfile& g, const std::vector<TrackSnapshot>& t, Report& r, WhoFn who)
    {
        const int n = (int) t.size();
        if (n < 2) return;

        std::array<double, kNumBands> P {};
        double maxP = 0;
        for (int b = 0; b < kNumBands; ++b) { for (auto& x : t) P[(size_t) b] += x.band[(size_t) b]; maxP = std::max (maxP, P[(size_t) b]); }

        std::vector<double> trackMax ((size_t) n, 0.0);
        for (int i = 0; i < n; ++i) for (auto v : t[(size_t) i].band) trackMax[(size_t) i] = std::max (trackMax[(size_t) i], v);

        struct Conflict { int i, j, bLo, bHi; double score, sumScore, weightedLogF; };
        std::vector<Conflict> conflicts;

        for (int i = 0; i < n; ++i)
            for (int j = i + 1; j < n; ++j)
            {
                int cur = -1;
                for (int b = 0; b < kNumBands; ++b)
                {
                    const float fc = bandCentreHz (b);
                    double score = 0;
                    if (fc >= 30.0f && fc <= 6000.0f && P[(size_t) b] > maxP * 0.004)
                    {
                        const double pi = t[(size_t) i].band[(size_t) b], pj = t[(size_t) j].band[(size_t) b];
                        const double si = pi / P[(size_t) b], sj = pj / P[(size_t) b];
                        const bool coreI = pi > trackMax[(size_t) i] * 0.03, coreJ = pj > trackMax[(size_t) j] * 0.03;
                        if (si >= 0.18 && sj >= 0.18 && coreI && coreJ) score = std::min (si, sj);
                    }
                    if (score > 0)
                    {
                        if (cur < 0) { conflicts.push_back ({ i, j, b, b, 0, 0, 0 }); cur = (int) conflicts.size() - 1; }
                        auto& c = conflicts[(size_t) cur];
                        c.bHi = b; c.score = std::max (c.score, score);
                        c.sumScore += score; c.weightedLogF += score * std::log2 (fc);
                    }
                    else cur = -1;
                }
            }

        std::sort (conflicts.begin(), conflicts.end(), [] (const Conflict& a, const Conflict& b)
                   { return a.sumScore > b.sumScore; });
        if (conflicts.size() > 12) conflicts.resize (12);

        for (auto& c : conflicts)
        {
            auto& A = t[(size_t) c.i]; auto& B = t[(size_t) c.j];
            const int pa = g.priority[(size_t) A.cat], pb = g.priority[(size_t) B.cat];
            bool cutA;
            if (pa != pb) cutA = pa < pb;
            else
            {
                double ia = 0, ib = 0;  // how much of each track's own sound lives in this range
                for (int b = c.bLo; b <= c.bHi; ++b) { ia += A.band[(size_t) b]; ib += B.band[(size_t) b]; }
                cutA = (ia / A.total) < (ib / B.total);
            }
            auto& loser = cutA ? A : B; auto& winner = cutA ? B : A;

            const float centre = std::pow (2.0f, (float) (c.weightedLogF / c.sumScore));
            const float lo = bandLowEdgeHz (c.bLo), hi = bandHighEdgeHz (c.bHi);
            const float q = juce::jlimit (0.7f, 4.0f, centre / (hi - lo));
            const float cut = -juce::jlimit (2.0f, 6.0f, 2.0f + 12.0f * (float) (c.score - 0.18));

            auto& fix = r.trackFixes[loser.slot];
            if (! addBell (fix, centre, cut, q)) continue;

            juce::String text = who (loser) + ": cut " + juce::String (-cut, 1) + " dB around " + formatHz (centre)
                              + " (Q " + juce::String (q, 1) + ") - it fights with " + who (winner) + " between "
                              + formatHz (lo) + " and " + formatHz (hi) + ".";
            const bool lowEnd = centre < 160.0f;
            const bool kickBass = (loser.cat == Category::Kick && winner.cat == Category::Bass808)
                               || (loser.cat == Category::Bass808 && winner.cat == Category::Kick);
            if (lowEnd && kickBass)
                text << " Also try sidechain-ducking \"" << loser.name << "\" from \"" << winner.name
                     << "\" (Fruity Limiter in COMP mode, sidechain fed from the " << winner.name << " insert).";
            r.advice.push_back ({ c.score > 0.3 ? 2 : 1, loser.slot, text });
        }
    }

    static bool addBell (Fix& f, float hz, float db, float q)
    {
        for (size_t k = 0; k < 3; ++k)   // merge with a nearby cut
            if (std::abs (f.bellDb[k]) > 0.05f && std::abs (std::log2 (f.bellHz[k] / hz)) < 0.5f)
            {
                f.bellDb[k] = std::min (f.bellDb[k], db);
                return true;
            }
        for (size_t k = 0; k < 3; ++k)
            if (std::abs (f.bellDb[k]) <= 0.05f) { f.bellHz[k] = hz; f.bellDb[k] = db; f.bellQ[k] = q; return true; }
        return false;
    }

    template <typename WhoFn>
    static void checkBalance (const GenreProfile& g, const std::vector<TrackSnapshot>& t, Report& r, WhoFn who)
    {
        if (t.size() < 3) return;
        double mixPow = 0;
        std::array<double, kNumCategories> catPow {};
        for (auto& x : t) { const double p = std::pow (10.0, x.lufs / 10.0); mixPow += p; catPow[(size_t) x.cat] += p; }
        const double mixDb = powToDb (mixPow);

        for (int c = 0; c < kNumCategories; ++c)
        {
            if (catPow[(size_t) c] <= 0 || g.relLevelDb[(size_t) c] >= kNoTarget) continue;
            const double dev = powToDb (catPow[(size_t) c]) - mixDb - g.relLevelDb[(size_t) c];
            if (std::abs (dev) < 3.5) continue;
            const float change = (float) juce::jlimit (-6.0, 6.0, -dev * 0.7);
            for (auto& x : t)
                if ((int) x.cat == c)
                {
                    r.trackFixes[x.slot].gainDb = change;
                    r.advice.push_back ({ std::abs (dev) > 6 ? 2 : 1, x.slot,
                        who (x) + " is about " + juce::String (std::abs (dev), 1) + " dB too " + (dev > 0 ? "loud" : "quiet")
                        + " for " + g.name + " -> " + (change < 0 ? "lower" : "raise") + " its fader by ~"
                        + juce::String (std::abs (change), 1) + " dB." });
                }
        }
    }

    template <typename WhoFn>
    static void checkPerTrack (const GenreProfile& g, const std::vector<TrackSnapshot>& t, Report& r, WhoFn who)
    {
        for (auto& x : t)
        {
            auto& fix = r.trackFixes[x.slot];

            if (x.peakDb > 0.0f)
                r.advice.push_back ({ 1, x.slot, who (x) + " peaks at +" + juce::String (x.peakDb, 1)
                    + " dBFS. FL won't clip internally, but plugins after it may - lower the level going into it." });

            // unnecessary low end
            float hpf = suggestedHighPassHz (x.cat);
            if (hpf <= 0 && (x.cat == Category::Kick || x.cat == Category::Bass808)) hpf = 25.0f;
            if (hpf > 0)
            {
                double below = 0;
                for (int b = 0; b < kNumBands; ++b) if (bandCentreHz (b) < hpf * 0.8f) below += x.band[(size_t) b];
                const double frac = below / x.total;
                if (frac > (hpf < 30 ? 0.05 : 0.03))
                {
                    fix.hpfHz = hpf;
                    r.advice.push_back ({ 1, x.slot, who (x) + " has " + juce::String (juce::roundToInt (frac * 100.0)) + "% of its energy below "
                        + formatHz (hpf) + " that does nothing but crowd the low end -> high-pass it at ~" + formatHz (hpf)
                        + " (Fruity Parametric EQ 2, band 1)." });
                }
            }

            // stereo low end
            if (x.lowSideRatio > 0.2)
            {
                double lowFrac = 0;
                for (int b = 0; b < kNumBands; ++b) if (bandCentreHz (b) < 160.0f) lowFrac += x.band[(size_t) b];
                lowFrac /= x.total;
                if (lowFrac > 0.1)
                {
                    fix.monoBelowHz = g.monoBelowHz;
                    r.advice.push_back ({ (x.cat == Category::Kick || x.cat == Category::Bass808) ? 2 : 1, x.slot,
                        who (x) + " has a wide/stereo low end -> make it mono below ~" + formatHz (g.monoBelowHz)
                        + " (Fruity Stereo Shaper or Stereo Enhancer) so it stays solid on club systems and phones." });
                }
            }

            if (x.correlation < -0.2)
                r.advice.push_back ({ 2, x.slot, who (x) + " is out of phase (correlation " + juce::String (x.correlation, 2)
                    + ") - it will partly disappear in mono. Check for a phase-inverted channel or an extreme stereo widener." });
        }
    }

    template <typename WhoFn>
    static void checkTonal (const GenreProfile& g, const std::vector<TrackSnapshot>& t, const MixSnapshot& mix, Report& r, WhoFn who)
    {
        std::array<double, kNumBands> bands {};
        if (mix.hasBands) bands = mix.band;
        else for (auto& x : t) for (int b = 0; b < kNumBands; ++b) bands[(size_t) b] += x.band[(size_t) b];

        std::array<double, kNumRegions> reg {}, target {};
        double total = 0, tTotal = 0;
        for (int b = 0; b < kNumBands; ++b) { reg[(size_t) regionForHz (bandCentreHz (b))] += bands[(size_t) b]; total += bands[(size_t) b]; }
        if (total <= 0) return;
        for (size_t k = 0; k < kNumRegions; ++k) { target[k] = std::pow (10.0, g.tonalDb[k] / 10.0); tTotal += target[k]; }

        for (size_t k = 0; k < kNumRegions; ++k)
        {
            const float dev = (float) powToDb ((reg[k] / total) / (target[k] / tTotal));
            r.regionDevDb[k] = dev;
            r.masterEqDb[k] = std::abs (dev) > 1.0f ? juce::jlimit (-4.0f, 3.0f, -dev * 0.6f) : 0.0f;
            if (std::abs (dev) < 2.5f) continue;

            const auto& R = regions()[k];
            juce::String text = juce::String ("Mix has ") + (dev > 0 ? "too much " : "too little ") + R.name + " ("
                              + formatHz (R.lowHz) + "-" + formatHz (R.highHz) + "): " + (dev > 0 ? "+" : "")
                              + juce::String (dev, 1) + " dB vs a typical " + g.name + " balance.";

            // who is responsible?
            std::vector<std::pair<double, const TrackSnapshot*>> contrib;
            double regTotal = 0;
            for (auto& x : t)
            {
                double p = 0;
                for (int b = 0; b < kNumBands; ++b) if (regionForHz (bandCentreHz (b)) == (int) k) p += x.band[(size_t) b];
                contrib.push_back ({ p, &x }); regTotal += p;
            }
            std::sort (contrib.begin(), contrib.end(), [] (auto& a, auto& b) { return a.first > b.first; });
            if (regTotal > 0 && ! contrib.empty())
            {
                text << (dev > 0 ? " Mostly coming from " : " Best candidates to boost: ");
                for (size_t i = 0; i < std::min<size_t> (2, contrib.size()); ++i)
                    text << (i ? " and " : "") << who (*contrib[i].second) << " (" << juce::String (juce::roundToInt (contrib[i].first / regTotal * 100.0)) << "%)";
                text << ".";
            }
            text << " The master EQ will " << (dev > 0 ? "cut " : "add ") << juce::String (std::abs (r.masterEqDb[k]), 1) << " dB here.";
            r.advice.push_back ({ std::abs (dev) > 4.5f ? 2 : 1, -1, text });
        }
    }

    static void checkLoudness (const GenreProfile& g, const MixSnapshot& mix, Report& r, float curGain, bool masteringWasOn)
    {
        if (mix.lufsIn <= -69) return;
        if (masteringWasOn && mix.lufsOut > -69)
            r.masterInGainDb = juce::jlimit (-12.0f, 18.0f, curGain + (float) (g.targetLufs - mix.lufsOut));
        else
            r.masterInGainDb = juce::jlimit (-12.0f, 18.0f, (float) (g.targetLufs - mix.lufsIn) + 1.0f);

        r.advice.push_back ({ 0, -1, "Your mix plays at " + juce::String (mix.lufsIn, 1) + " LUFS before mastering. "
            + juce::String (g.name) + " target ~ " + juce::String (g.targetLufs, 1) + " LUFS -> the master chain sets its input gain to "
            + juce::String (r.masterInGainDb, 1) + " dB, then limits to " + juce::String (g.ceilingDb, 1) + " dBFS. "
            + (masteringWasOn ? "" : "Listen once more with Mastering ON to fine-tune the loudness.") });

        if (mix.peakDb > -0.5f)
            r.advice.push_back ({ 1, -1, "The master bus is peaking at " + juce::String (mix.peakDb, 1)
                + " dBFS before MixPilot. Pull all faders down 3-6 dB (or put Fruity Balance first on the master) to leave headroom." });
        if (mix.correlation < 0.1)
            r.advice.push_back ({ 2, -1, "The whole mix has very low stereo correlation (" + juce::String (mix.correlation, 2)
                + ") - it may sound hollow or lose parts in mono." });
        r.advice.push_back ({ 0, -1, juce::String (g.name) + " reminder: " + g.tip });
    }
};
} // namespace mp
