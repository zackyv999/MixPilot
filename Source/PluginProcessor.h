#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "MixAdvisor.h"

class MixPilotProcessor : public juce::AudioProcessor, private juce::Timer
{
public:
    MixPilotProcessor();
    ~MixPilotProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "MixPilot"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;
    void updateTrackProperties (const TrackProperties& properties) override;

    //==============================================================================
    juce::AudioProcessorValueTreeState apvts;

    bool isMasterRole() const       { return roleParam->load() > 0.5f; }
    bool isActiveMaster() const     { return slot >= 0 && mp::MixBus::get().masterSlot.load() == slot; }
    bool anotherMasterExists() const;
    int  getSlot() const            { return slot; }
    const mp::GenreProfile& genre() const;

    juce::String getDisplayName() const;
    void setUserName (const juce::String& n);
    juce::String getUserName() const { return userName; }
    juce::String getHostName() const { return hostName; }

    // Master workflow (message thread)
    void startListening();
    void stopListening();
    bool isListening() const        { return mp::MixBus::get().learning.load() && listeningOwner; }
    double listeningSeconds() const;
    void applyFixes();
    void clearFixes();
    const mp::Report& getReport() const { return report; }
    bool fixesApplied() const       { return applied; }

    std::atomic<float> outShortLufs { -100.0f };
    float getGainReductionDb() const { return chain.grDb.load(); }
    mp::MasterChain::Settings getMasterSettings() const;
    std::function<void()> onReportChanged;

private:
    void timerCallback() override;
    void runAnalysis();
    void pushMasterSettings();

    std::atomic<float>* roleParam = nullptr;
    std::atomic<float>* categoryParam = nullptr;
    std::atomic<float>* genreParam = nullptr;
    std::atomic<float>* amountParam = nullptr;
    std::atomic<float>* fixesParam = nullptr;
    std::atomic<float>* masterOnParam = nullptr;
    std::atomic<float>* monoBassParam = nullptr;

    int slot = -1;
    juce::String hostName, userName;

    mp::Analyzer analyzer;
    mp::LoudnessMeter outMeter;
    mp::TrackCorrector corrector;
    mp::MasterChain chain;
    double sampleRate = 44100.0;
    unsigned int seenGeneration = 0;

    // master state
    std::array<float, mp::kNumRegions> masterEqDb {};
    float masterInGainDb = 0.0f;
    juce::int64 analysisDueMs = 0;
    int lastLearnedBlocks = -1;
    std::atomic<bool> masteringWasOnDuringListen { false };
    bool listeningOwner = false;
    juce::int64 listenStartMs = 0;
    mp::Report report;
    bool applied = false;
    int lastGenre = -1, lastMonoBass = -1; float lastAmount = -1.0f;
    juce::SpinLock settingsLock;
    mp::MasterChain::Settings pendingSettings;
    std::atomic<bool> settingsDirty { false };

    // Track role: the last "Fix amount" (%) received from the master, kept if the master goes away
    std::atomic<float> trackAmount { 75.0f };

    JUCE_DECLARE_WEAK_REFERENCEABLE (MixPilotProcessor)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MixPilotProcessor)
};
