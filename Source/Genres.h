#pragma once
// MixPilot - genre profiles, track categories and frequency regions.
// All numbers here are *starting points* based on common practice for each style.
// Tweak them freely - this file is the "taste" of the plugin.

#include <array>
#include <cmath>
#include <juce_core/juce_core.h>

namespace mp
{
//==============================================================================
enum class Category
{
    Kick, SnareClap, HatsPerc, Bass808, LeadVocal, BackingVocal,
    Guitar, KeysSynth, Pad, FX, Other, Count
};
constexpr int kNumCategories = (int) Category::Count;

inline const juce::StringArray& categoryNames()
{
    static const juce::StringArray names { "Kick", "Snare / Clap", "Hats / Perc", "Bass / 808",
                                           "Lead Vocal", "Backing Vocals", "Guitar",
                                           "Keys / Synth / Lead", "Pad / Atmos", "FX", "Other" };
    return names;
}

// Typical high-pass point for each category (0 = don't suggest one).
inline float suggestedHighPassHz (Category c)
{
    switch (c)
    {
        case Category::SnareClap:    return 70.0f;
        case Category::HatsPerc:     return 250.0f;
        case Category::LeadVocal:    return 80.0f;
        case Category::BackingVocal: return 120.0f;
        case Category::Guitar:       return 80.0f;
        case Category::KeysSynth:    return 90.0f;
        case Category::Pad:          return 120.0f;
        case Category::FX:           return 150.0f;
        case Category::Kick: case Category::Bass808: case Category::Other: case Category::Count:
        default:                     return 0.0f;
    }
}

//==============================================================================
// Analysis bands: 30 third-octave bands from 25 Hz to 20 kHz.
constexpr int kNumBands = 30;
inline float bandCentreHz (int b)   { return 25.0f * std::pow (2.0f, (float) b / 3.0f); }
inline float bandLowEdgeHz (int b)  { return bandCentreHz (b) * std::pow (2.0f, -1.0f / 6.0f); }
inline float bandHighEdgeHz (int b) { return bandCentreHz (b) * std::pow (2.0f, 1.0f / 6.0f); }

// Six broad regions used for tonal balance and the master EQ.
constexpr int kNumRegions = 6;
struct Region { const char* name; float lowHz, highHz, eqHz; };
inline const std::array<Region, kNumRegions>& regions()
{
    static const std::array<Region, kNumRegions> r {{
        { "Sub",       20.0f,    60.0f,    50.0f },
        { "Bass",      60.0f,   250.0f,   120.0f },
        { "Low-mids", 250.0f,   800.0f,   450.0f },
        { "Mids",     800.0f,  2500.0f,  1400.0f },
        { "High-mids",2500.0f, 6000.0f,  4000.0f },
        { "Air",      6000.0f, 20000.0f, 9000.0f },
    }};
    return r;
}
inline int regionForHz (float hz)
{
    for (int i = 0; i < kNumRegions; ++i)
        if (hz < regions()[(size_t) i].highHz) return i;
    return kNumRegions - 1;
}

//==============================================================================
constexpr float kNoTarget = 999.0f;

struct GenreProfile
{
    const char* name;
    float targetLufs;                                    // integrated loudness of the master
    float ceilingDb;                                     // limiter ceiling (dBFS)
    std::array<float, kNumRegions> tonalDb;              // energy share of each region (dB, relative)
    std::array<float, kNumCategories> relLevelDb;        // category loudness relative to the whole mix
    std::array<int, kNumCategories> priority;            // who "wins" when two tracks fight (higher wins)
    float compThreshDb, compRatio, compAttackMs, compReleaseMs;
    float monoBelowHz;                                   // keep everything below this mono
    const char* tip;                                     // one-line style reminder shown in reports
};

//                                Kick Snr  Hats Bass LVox BVox Gtr  Keys Pad  FX   Other
inline const std::array<GenreProfile, 8>& genres()
{
    static const std::array<GenreProfile, 8> g {{
        { "Pop", -9.0f, -1.0f,
          { -9, -4, -8, -11, -15, -18 },
          { -9, -9, -16, -8, -4, -12, -12, -11, -15, -18, kNoTarget },
          {  9,  8,   5,  8, 10,   6,   6,   6,   3,   2,  4 },
          -12.0f, 2.0f, 30.0f, 120.0f, 100.0f,
          "Vocal on top, tight low end, bright but smooth top." },

        { "Rock", -9.0f, -1.0f,
          { -12, -5, -7, -9, -13, -18 },
          { -9, -7, -16, -9, -5, -12, -7, -13, -17, -18, kNoTarget },
          {  9,  8,   5,  8, 10,   6,   7,   5,   3,   2,  4 },
          -12.0f, 2.5f, 20.0f, 150.0f, 90.0f,
          "Guitars and snare carry the energy; keep low-mids from getting muddy." },

        { "Metal", -7.5f, -1.0f,
          { -12, -6, -7, -8, -12, -17 },
          { -9, -8, -15, -10, -7, -13, -5, -14, -17, -18, kNoTarget },
          {  9,  8,   5,  7, 10,   6,   8,   5,   3,   2,  4 },
          -10.0f, 2.0f, 20.0f, 120.0f, 90.0f,
          "Clicky kick, wall of guitars; carve space instead of turning things up." },

        { "Hip-Hop / Trap", -7.5f, -1.0f,
          { -4, -5, -11, -13, -16, -18 },
          { -8, -9, -15, -5, -5, -13, -12, -11, -15, -18, kNoTarget },
          {  8,  8,   5, 10, 10,   6,   5,   6,   3,   2,  4 },
          -10.0f, 2.0f, 30.0f, 100.0f, 120.0f,
          "808 owns the sub, vocal owns the mids; kick lives above the 808." },

        { "Heavy Techno", -7.0f, -1.0f,
          { -5, -4, -10, -13, -16, -19 },
          { -4, -11, -13, -8, -9, -15, -14, -10, -14, -15, kNoTarget },
          { 10,  7,   6,  8,  7,   5,   5,   7,   3,   3,  4 },
          -10.0f, 2.5f, 30.0f, 80.0f, 140.0f,
          "Kick is king - everything ducks around it; mono, solid sub." },

        { "House / EDM", -8.0f, -1.0f,
          { -6, -4, -9, -12, -15, -17 },
          { -5, -10, -12, -7, -7, -13, -13, -10, -14, -15, kNoTarget },
          { 10,  7,   6,  8,  9,   5,   5,   7,   3,   3,  4 },
          -10.0f, 2.0f, 30.0f, 100.0f, 130.0f,
          "Kick and bass take turns; leads and vocals bright and wide." },

        { "Lo-fi / Chill", -13.0f, -1.0f,
          { -9, -4, -7, -11, -17, -21 },
          { -9, -10, -15, -9, -6, -13, -9, -6, -12, -16, kNoTarget },
          {  8,  7,   5,  8, 10,   6,   7,   8,   4,   2,  4 },
          -16.0f, 3.0f, 20.0f, 200.0f, 100.0f,
          "Warm and dynamic; a darker top end is part of the sound." },

        { "Acoustic / Jazz", -14.0f, -1.0f,
          { -13, -5, -7, -9, -14, -18 },
          { -12, -12, -18, -10, -4, -11, -6, -7, -15, -20, kNoTarget },
          {  7,  7,   5,  8, 10,   6,   9,   9,   3,   2,  4 },
          -14.0f, 1.5f, 40.0f, 200.0f, 80.0f,
          "Natural dynamics; light touch on compression and EQ." },
    }};
    return g;
}

inline juce::StringArray genreNames()
{
    juce::StringArray s;
    for (auto& g : genres()) s.add (g.name);
    return s;
}

inline juce::String formatHz (float hz)
{
    if (hz >= 1000.0f) return juce::String (hz / 1000.0f, hz >= 10000.0f ? 0 : 1) + " kHz";
    return juce::String (juce::roundToInt (hz)) + " Hz";
}
} // namespace mp
