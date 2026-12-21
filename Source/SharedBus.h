#pragma once
// MixPilot - the shared "bus" that lets every MixPilot instance in your FL Studio
// project talk to each other. FL Studio loads all instances of a plugin into the same
// process, so a single static object is visible to all of them.
// (If you set the plugin to "bridged"/separate process in FL's wrapper, linking won't work.)

#include <array>
#include <atomic>
#include <map>
#include <mutex>
#include "Genres.h"

namespace mp
{
//==============================================================================
struct Fix
{
    float gainDb = 0.0f;
    float hpfHz = 0.0f;
    float monoBelowHz = 0.0f;
    std::array<float, 3> bellHz { 0, 0, 0 }, bellDb { 0, 0, 0 }, bellQ { 1, 1, 1 };

    bool isEmpty() const
    {
        if (std::abs (gainDb) > 0.05f || hpfHz > 0 || monoBelowHz > 0) return false;
        for (auto d : bellDb) if (std::abs (d) > 0.05f) return false;
        return true;
    }

    juce::String summary() const
    {
        juce::StringArray parts;
        if (std::abs (gainDb) > 0.05f) parts.add ((gainDb > 0 ? "+" : "") + juce::String (gainDb, 1) + " dB level");
        if (hpfHz > 0) parts.add ("HPF " + formatHz (hpfHz));
        for (size_t i = 0; i < 3; ++i)
            if (std::abs (bellDb[i]) > 0.05f)
                parts.add (juce::String (bellDb[i], 1) + " dB @ " + formatHz (bellHz[i]));
        if (monoBelowHz > 0) parts.add ("mono < " + formatHz (monoBelowHz));
        return parts.isEmpty() ? juce::String ("none") : parts.joinIntoString (", ");
    }
};

constexpr int kFixFloats = 12;
inline void fixToArray (const Fix& f, float* a)
{
    a[0] = f.gainDb; a[1] = f.hpfHz; a[2] = f.monoBelowHz;
    for (size_t i = 0; i < 3; ++i) { a[3 + i * 3] = f.bellHz[i]; a[4 + i * 3] = f.bellDb[i]; a[5 + i * 3] = f.bellQ[i]; }
}
inline Fix fixFromArray (const float* a)
{
    Fix f; f.gainDb = a[0]; f.hpfHz = a[1]; f.monoBelowHz = a[2];
    for (size_t i = 0; i < 3; ++i) { f.bellHz[i] = a[3 + i * 3]; f.bellDb[i] = a[4 + i * 3]; f.bellQ[i] = a[5 + i * 3]; }
    return f;
}

//==============================================================================
// One slot per plugin instance. Audio thread of the owner writes the analysis values,
// the master's message thread reads them and writes the fix values back.
struct TrackSlot
{
    std::atomic<bool> inUse { false };
    std::atomic<bool> isMaster { false };
    std::atomic<int>  category { (int) Category::Other };

    std::mutex nameMutex;
    juce::String name;

    // live values (for meters)
    std::array<std::atomic<float>, kNumBands> liveBandDb {};
    std::atomic<float> liveShortLufs { -100.0f }, livePeakDb { -100.0f };

    // learned values (accumulated while "Listen" is active)
    std::array<std::atomic<double>, kNumBands> learnBandSum {};
    std::atomic<double> learnTotalFrames { 0 }, learnActiveFrames { 0 };
    std::atomic<double> lowMidPow { 0 }, lowSidePow { 0 }, sumLL { 0 }, sumRR { 0 }, sumLR { 0 };
    std::atomic<float>  learnPeakDb { -100.0f };
    std::atomic<float>  learnLufs { -100.0f };   // gated integrated loudness, updated by the owner's timer

    // fix sent from the master
    std::array<std::atomic<float>, kFixFloats> fix {};
    std::atomic<int> fixVersion { 0 };

    juce::String getName()                      { std::lock_guard<std::mutex> l (nameMutex); return name; }
    void setName (const juce::String& n)        { std::lock_guard<std::mutex> l (nameMutex); name = n; }

    Fix readFix() const
    {
        float a[kFixFloats];
        for (int i = 0; i < kFixFloats; ++i) a[i] = fix[(size_t) i].load();
        return fixFromArray (a);
    }
    void writeFix (const Fix& f)
    {
        float a[kFixFloats];
        fixToArray (f, a);
        for (int i = 0; i < kFixFloats; ++i) fix[(size_t) i].store (a[i]);
        fixVersion.fetch_add (1);
    }

    void clearLearned()
    {
        for (auto& b : learnBandSum) b.store (0);
        learnTotalFrames = 0; learnActiveFrames = 0;
        lowMidPow = 0; lowSidePow = 0; sumLL = 0; sumRR = 0; sumLR = 0;
        learnPeakDb = -100.0f; learnLufs = -100.0f;
    }
};

//==============================================================================
struct MixBus
{
    static MixBus& get() { static MixBus bus; return bus; }

    static constexpr int kMaxSlots = 128;
    std::array<TrackSlot, kMaxSlots> slots;

    std::atomic<bool> learning { false };
    std::atomic<unsigned int> learnGeneration { 0 };
    std::atomic<int> masterSlot { -1 };
    std::atomic<int> genre { 0 };
    std::atomic<float> fixAmount { 75.0f };   // the master's "Fix amount" (%); only valid while masterSlot >= 0

    std::mutex adviceMutex;
    std::map<int, juce::StringArray> adviceBySlot;   // advice lines per track slot (message thread)

    int acquire()
    {
        for (int i = 0; i < kMaxSlots; ++i)
        {
            bool expected = false;
            if (slots[(size_t) i].inUse.compare_exchange_strong (expected, true))
            {
                auto& s = slots[(size_t) i];
                s.isMaster = false;
                s.category = (int) Category::Other;
                s.setName ({});
                s.clearLearned();
                s.writeFix ({});
                for (auto& b : s.liveBandDb) b.store (-120.0f);
                return i;
            }
        }
        return -1;
    }

    void release (int i)
    {
        if (i < 0 || i >= kMaxSlots) return;
        int m = i;
        masterSlot.compare_exchange_strong (m, -1);
        slots[(size_t) i].isMaster = false;
        slots[(size_t) i].inUse = false;
        std::lock_guard<std::mutex> l (adviceMutex);
        adviceBySlot.erase (i);
    }

    juce::StringArray adviceFor (int slot)
    {
        std::lock_guard<std::mutex> l (adviceMutex);
        auto it = adviceBySlot.find (slot);
        return it != adviceBySlot.end() ? it->second : juce::StringArray();
    }

private:
    MixBus() = default;
};
} // namespace mp
