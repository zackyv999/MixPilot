#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"

//==============================================================================
class RegionChart : public juce::Component
{
public:
    explicit RegionChart (MixPilotProcessor& p) : proc (p) { live.fill (0.0f); }
    void update();
    void paint (juce::Graphics&) override;
private:
    MixPilotProcessor& proc;
    std::array<float, mp::kNumRegions> live;
};

class TrackList : public juce::Component
{
public:
    void paint (juce::Graphics&) override;
};

class SpectrumView : public juce::Component
{
public:
    explicit SpectrumView (MixPilotProcessor& p) : proc (p) {}
    void paint (juce::Graphics&) override;
private:
    MixPilotProcessor& proc;
};

//==============================================================================
class MixPilotEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit MixPilotEditor (MixPilotProcessor&);
    ~MixPilotEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void updateVisibility();
    void refreshReport();
    void setupCombo (juce::ComboBox&, const juce::StringArray&);

    MixPilotProcessor& proc;
    juce::LookAndFeel_V4 laf;
    using CA = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;

    juce::Label title, subtitle;
    juce::ComboBox roleBox;
    std::unique_ptr<CA> roleAtt;

    // master view
    juce::Label genreLabel, amountLabel, statusLabel, meterLabel, adviceTitle, tracksTitle, balanceTitle;
    juce::ComboBox genreBox;
    juce::Slider amountSlider;
    juce::ToggleButton masterOnBtn { "Mastering chain" }, monoBassBtn { "Mono bass" };
    juce::TextButton listenBtn { "Listen" }, applyBtn { "Apply fixes" }, clearBtn { "Clear fixes" }, copyBtn { "Copy report" };
    juce::TextEditor adviceBox;
    RegionChart regionChart;
    TrackList trackList;
    std::unique_ptr<CA> genreAtt;
    std::unique_ptr<SA> amountAtt;
    std::unique_ptr<BA> masterOnAtt, monoBassAtt;

    // track view
    juce::Label categoryLabel, nameLabel, linkLabel, fixLabel, trackAdviceTitle;
    juce::ComboBox categoryBox;
    juce::TextEditor nameEditor;
    juce::ToggleButton fixesBtn { "Apply MixPilot fixes on this track" };
    SpectrumView spectrum;
    juce::TextEditor trackAdviceBox;
    std::unique_ptr<CA> categoryAtt;
    std::unique_ptr<BA> fixesAtt;

    bool lastRoleMaster = false;
    juce::String lastTrackAdvice;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MixPilotEditor)
};
