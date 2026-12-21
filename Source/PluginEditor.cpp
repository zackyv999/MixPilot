#include "PluginEditor.h"

using namespace mp;

namespace colours
{
    const juce::Colour bg       { 0xff15171c };
    const juce::Colour panel    { 0xff1e2128 };
    const juce::Colour text     { 0xffe6e8ec };
    const juce::Colour dim      { 0xff8a909c };
    const juce::Colour accent   { 0xff4fc3f7 };
    const juce::Colour good     { 0xff66bb6a };
    const juce::Colour warn     { 0xffffb74d };
    const juce::Colour bad      { 0xffef5350 };
}

//==============================================================================
void RegionChart::update()
{
    auto& bus = MixBus::get();
    const int s = proc.getSlot();
    if (s < 0) return;
    auto& slot = bus.slots[(size_t) s];
    std::array<double, kNumRegions> reg {}, tgt {};
    double total = 0, tTotal = 0;
    for (int b = 0; b < kNumBands; ++b)
    {
        const double p = std::pow (10.0, slot.liveBandDb[(size_t) b].load() / 10.0);
        reg[(size_t) regionForHz (bandCentreHz (b))] += p; total += p;
    }
    const auto& g = proc.genre();
    for (size_t k = 0; k < kNumRegions; ++k) { tgt[k] = std::pow (10.0, g.tonalDb[k] / 10.0); tTotal += tgt[k]; }
    const bool silent = total < 1.0e-9;
    for (size_t k = 0; k < kNumRegions; ++k)
    {
        const float dev = silent ? 0.0f : (float) powToDb ((reg[k] / total) / (tgt[k] / tTotal));
        live[k] += (juce::jlimit (-12.0f, 12.0f, dev) - live[k]) * 0.15f;
    }
    repaint();
}

void RegionChart::paint (juce::Graphics& gr)
{
    auto r = getLocalBounds().toFloat();
    gr.setColour (colours::panel); gr.fillRoundedRectangle (r, 6.0f);
    r.reduce (8, 6);
    auto labels = r.removeFromBottom (16);
    const float mid = r.getCentreY(), range = 10.0f, scale = r.getHeight() * 0.5f / range;

    gr.setColour (colours::dim.withAlpha (0.3f));
    for (float d : { -6.0f, -3.0f, 3.0f, 6.0f }) gr.drawHorizontalLine ((int) (mid - d * scale), r.getX(), r.getRight());
    gr.setColour (colours::dim); gr.drawHorizontalLine ((int) mid, r.getX(), r.getRight());

    const float w = r.getWidth() / kNumRegions;
    const auto& rep = proc.getReport();
    for (int k = 0; k < kNumRegions; ++k)
    {
        const float x = r.getX() + w * (float) k;
        const float v = live[(size_t) k];
        const float a = std::abs (v);
        gr.setColour (a < 2.0f ? colours::good : a < 4.5f ? colours::warn : colours::bad);
        const float y0 = mid, y1 = mid - v * scale;
        gr.fillRect (juce::Rectangle<float> (x + w * 0.25f, std::min (y0, y1), w * 0.5f, std::max (2.0f, std::abs (y1 - y0))));
        if (rep.valid)
        {
            gr.setColour (colours::text);
            const float ly = mid - juce::jlimit (-12.0f, 12.0f, rep.regionDevDb[(size_t) k]) * scale;
            gr.drawLine (x + w * 0.15f, ly, x + w * 0.85f, ly, 2.0f);
        }
        gr.setColour (colours::dim); gr.setFont (12.0f);
        gr.drawText (regions()[(size_t) k].name, juce::Rectangle<float> (x, labels.getY(), w, 16), juce::Justification::centred);
    }
    gr.setColour (colours::dim); gr.setFont (11.0f);
    gr.drawText ("too much", r.removeFromTop (14), juce::Justification::topRight);
    gr.drawText ("too little", r.removeFromBottom (14), juce::Justification::bottomRight);
}

//==============================================================================
void TrackList::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (colours::panel); g.fillRoundedRectangle (r, 6.0f);
    auto area = getLocalBounds().reduced (8, 6);

    auto& bus = MixBus::get();
    std::vector<int> ids;
    for (int i = 0; i < MixBus::kMaxSlots; ++i)
        if (bus.slots[(size_t) i].inUse && ! bus.slots[(size_t) i].isMaster) ids.push_back (i);

    if (ids.empty())
    {
        g.setColour (colours::dim); g.setFont (13.0f);
        g.drawFittedText ("No tracks linked yet.\nAdd MixPilot to your mixer inserts (Role = Track) and set each one's track type.",
                          area, juce::Justification::centred, 4);
        return;
    }

    const int rowH = juce::jlimit (12, 22, area.getHeight() / (int) ids.size());
    g.setFont ((float) juce::jmin (13, rowH - 2));
    for (int i : ids)
    {
        if (area.getHeight() < rowH) break;
        auto row = area.removeFromTop (rowH);
        auto& s = bus.slots[(size_t) i];
        const Fix f = s.readFix();
        const bool hasAdvice = ! bus.adviceFor (i).isEmpty();

        g.setColour (hasAdvice ? colours::warn : colours::text);
        g.drawText (s.getName(), row.removeFromLeft (150), juce::Justification::centredLeft, true);
        g.setColour (colours::dim);
        g.drawText (categoryNames()[s.category.load()], row.removeFromLeft (120), juce::Justification::centredLeft, true);

        auto meter = row.removeFromLeft (120).reduced (2, rowH / 4).toFloat();
        g.setColour (colours::bg); g.fillRect (meter);
        const float lufs = s.liveShortLufs.load();
        const float frac = juce::jlimit (0.0f, 1.0f, (lufs + 60.0f) / 60.0f);
        g.setColour (colours::accent); g.fillRect (meter.withWidth (meter.getWidth() * frac));
        row.removeFromLeft (8);
        g.setColour (f.isEmpty() ? colours::dim : colours::good);
        g.drawText (f.isEmpty() ? juce::String ("no fixes") : f.summary(), row, juce::Justification::centredLeft, true);
    }
}

//==============================================================================
void SpectrumView::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (colours::panel); g.fillRoundedRectangle (r, 6.0f);
    r.reduce (8, 6);
    auto labels = r.removeFromBottom (14);
    const int s = proc.getSlot();
    if (s < 0) return;
    auto& slot = MixBus::get().slots[(size_t) s];
    const float w = r.getWidth() / kNumBands;
    for (int b = 0; b < kNumBands; ++b)
    {
        const float db = slot.liveBandDb[(size_t) b].load();
        const float frac = juce::jlimit (0.0f, 1.0f, (db + 100.0f) / 90.0f);
        const float h = r.getHeight() * frac;
        g.setColour (colours::accent.withAlpha (0.85f));
        g.fillRect (juce::Rectangle<float> (r.getX() + w * (float) b + 1, r.getBottom() - h, w - 2, h));
    }
    g.setColour (colours::dim); g.setFont (11.0f);
    for (int b : { 0, 6, 12, 18, 24, 29 })
        g.drawText (formatHz (bandCentreHz (b)), juce::Rectangle<float> (r.getX() + w * (float) b - 10, labels.getY(), 50, 14),
                    juce::Justification::centredLeft);
}

//==============================================================================
MixPilotEditor::MixPilotEditor (MixPilotProcessor& p)
    : AudioProcessorEditor (&p), proc (p), regionChart (p), spectrum (p)
{
    laf.setColourScheme ({ colours::bg, colours::panel, colours::panel, colours::dim, colours::text,
                           colours::accent, juce::Colours::black, colours::accent, colours::text });
    setLookAndFeel (&laf);

    auto initLabel = [this] (juce::Label& l, const juce::String& t, float size, juce::Colour c)
    {
        l.setText (t, juce::dontSendNotification); l.setFont (juce::FontOptions (size)); l.setColour (juce::Label::textColourId, c);
        addAndMakeVisible (l);
    };
    initLabel (title, "MixPilot", 24.0f, colours::text);
    initLabel (subtitle, "", 13.0f, colours::dim);
    initLabel (genreLabel, "Genre", 13.0f, colours::dim);
    initLabel (amountLabel, "Fix amount", 13.0f, colours::dim);
    initLabel (statusLabel, "", 13.0f, colours::text);
    initLabel (meterLabel, "", 13.0f, colours::text);
    initLabel (adviceTitle, "What to do", 15.0f, colours::text);
    initLabel (tracksTitle, "Linked tracks", 15.0f, colours::text);
    initLabel (balanceTitle, "Tonal balance vs genre (bars = live, white line = last analysis)", 13.0f, colours::dim);
    initLabel (categoryLabel, "Track type", 13.0f, colours::dim);
    initLabel (nameLabel, "Name in reports", 13.0f, colours::dim);
    initLabel (linkLabel, "", 13.0f, colours::text);
    initLabel (fixLabel, "", 13.0f, colours::text);
    initLabel (trackAdviceTitle, "Advice for this track", 15.0f, colours::text);

    setupCombo (roleBox, { "Track", "Master" });
    roleAtt = std::make_unique<CA> (proc.apvts, "role", roleBox);

    setupCombo (genreBox, genreNames());
    genreAtt = std::make_unique<CA> (proc.apvts, "genre", genreBox);

    amountSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    amountSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 56, 20);
    amountSlider.setTextValueSuffix (" %");
    addAndMakeVisible (amountSlider);
    amountAtt = std::make_unique<SA> (proc.apvts, "amount", amountSlider);

    for (auto* b : { &masterOnBtn, &monoBassBtn, &fixesBtn }) addAndMakeVisible (*b);
    masterOnAtt = std::make_unique<BA> (proc.apvts, "masterOn", masterOnBtn);
    monoBassAtt = std::make_unique<BA> (proc.apvts, "monoBass", monoBassBtn);
    fixesAtt = std::make_unique<BA> (proc.apvts, "fixes", fixesBtn);

    for (auto* b : { &listenBtn, &applyBtn, &clearBtn, &copyBtn }) addAndMakeVisible (*b);
    listenBtn.setColour (juce::TextButton::buttonColourId, colours::accent.darker (0.4f));
    listenBtn.onClick = [this]
    {
        if (proc.isListening()) proc.stopListening(); else proc.startListening();
    };
    applyBtn.onClick = [this] { proc.applyFixes(); refreshReport(); };
    clearBtn.onClick = [this] { proc.clearFixes(); refreshReport(); };
    copyBtn.onClick = [this] { juce::SystemClipboard::copyTextToClipboard (proc.getReport().asText (proc.genre().name)); };

    for (auto* ed : { &adviceBox, &trackAdviceBox })
    {
        ed->setMultiLine (true); ed->setReadOnly (true); ed->setScrollbarsShown (true); ed->setCaretVisible (false);
        ed->setColour (juce::TextEditor::backgroundColourId, colours::panel);
        ed->setColour (juce::TextEditor::outlineColourId, colours::panel);
        ed->setFont (juce::FontOptions (14.0f));
        addAndMakeVisible (*ed);
    }

    addAndMakeVisible (regionChart);
    addAndMakeVisible (trackList);
    addAndMakeVisible (spectrum);

    setupCombo (categoryBox, categoryNames());
    categoryAtt = std::make_unique<CA> (proc.apvts, "category", categoryBox);

    nameEditor.setTextToShowWhenEmpty ("(uses FL's track name)", colours::dim);
    nameEditor.setText (proc.getUserName(), juce::dontSendNotification);
    nameEditor.onTextChange = [this] { proc.setUserName (nameEditor.getText()); };
    addAndMakeVisible (nameEditor);

    proc.onReportChanged = [safe = juce::Component::SafePointer<MixPilotEditor> (this)]
    {
        if (safe != nullptr) safe->refreshReport();
    };

    lastRoleMaster = proc.isMasterRole();
    setSize (920, 640);
    updateVisibility();
    refreshReport();
    startTimerHz (15);
}

MixPilotEditor::~MixPilotEditor()
{
    proc.onReportChanged = nullptr;
    setLookAndFeel (nullptr);
}

void MixPilotEditor::setupCombo (juce::ComboBox& box, const juce::StringArray& items)
{
    box.addItemList (items, 1);
    addAndMakeVisible (box);
}

void MixPilotEditor::updateVisibility()
{
    const bool m = proc.isMasterRole();
    for (juce::Component* c : std::initializer_list<juce::Component*> { &genreLabel, &genreBox, &amountLabel, &amountSlider, &masterOnBtn,
                                &monoBassBtn, &listenBtn, &applyBtn, &clearBtn, &copyBtn, &statusLabel, &meterLabel,
                                &adviceTitle, &adviceBox, &regionChart, &trackList, &tracksTitle, &balanceTitle })
        c->setVisible (m);
    for (juce::Component* c : std::initializer_list<juce::Component*> { &categoryLabel, &categoryBox, &nameLabel, &nameEditor, &fixesBtn,
                                &linkLabel, &fixLabel, &spectrum, &trackAdviceTitle, &trackAdviceBox })
        c->setVisible (! m);
    subtitle.setText (m ? "MASTER - put this last on FL's Master track" : "TRACK - put this last on a mixer insert",
                      juce::dontSendNotification);
    resized();
}

void MixPilotEditor::refreshReport()
{
    adviceBox.clear();
    const auto& rep = proc.getReport();
    if (! rep.valid)
    {
        adviceBox.setColour (juce::TextEditor::textColourId, colours::dim);
        adviceBox.insertTextAtCaret ("How to use:\n\n"
            "1. Add MixPilot to the inserts you want analysed (Role = Track) and pick each one's track type.\n"
            "2. Pick your genre above.\n"
            "3. Press Listen and play the song (whole song, or at least the busiest part).\n"
            "4. Press Stop - MixPilot tells you what to change.\n"
            "5. Do it yourself, or press Apply fixes to let MixPilot do it (use Fix amount to dial it back).\n");
        return;
    }
    for (auto& a : rep.advice)
    {
        adviceBox.setColour (juce::TextEditor::textColourId, a.severity == 2 ? colours::bad : a.severity == 1 ? colours::warn : colours::dim);
        adviceBox.insertTextAtCaret (a.severity == 2 ? "!  " : a.severity == 1 ? ">  " : "i  ");
        adviceBox.setColour (juce::TextEditor::textColourId, colours::text);
        adviceBox.insertTextAtCaret (a.text + "\n\n");
    }
    adviceBox.moveCaretToTop (false);
}

void MixPilotEditor::timerCallback()
{
    if (proc.isMasterRole() != lastRoleMaster) { lastRoleMaster = proc.isMasterRole(); updateVisibility(); }

    if (lastRoleMaster)
    {
        const bool listening = proc.isListening();
        listenBtn.setButtonText (listening ? "Stop & analyse" : "Listen");
        applyBtn.setEnabled (proc.getReport().valid && ! listening);

        juce::String status;
        if (proc.anotherMasterExists()) status = "Another MixPilot is already the Master - set this one to Track, or remove the other.";
        else if (listening) status = "Listening... " + juce::String (juce::roundToInt (proc.listeningSeconds())) + " s  - play your song now.";
        else if (proc.fixesApplied()) status = "Fixes applied. Listen again any time to re-check.";
        else if (proc.getReport().valid) status = "Analysis ready. Apply the fixes or do them by hand.";
        else status = "Ready. Press Listen and hit play in FL.";
        statusLabel.setText (status, juce::dontSendNotification);

        const auto st = proc.getMasterSettings();
        meterLabel.setText ("Out: " + juce::String (proc.outShortLufs.load(), 1) + " LUFS (target " + juce::String (proc.genre().targetLufs, 1)
                            + ")   GR: " + juce::String (proc.getGainReductionDb(), 1) + " dB   Input gain: "
                            + juce::String (st.inGainDb, 1) + " dB", juce::dontSendNotification);
        regionChart.update();
        trackList.repaint();
    }
    else
    {
        auto& bus = MixBus::get();
        const bool linked = bus.masterSlot.load() >= 0;
        linkLabel.setText (linked ? "Linked to MixPilot Master" : "No Master found - add MixPilot to FL's Master track and set Role = Master",
                           juce::dontSendNotification);
        linkLabel.setColour (juce::Label::textColourId, linked ? colours::good : colours::warn);
        if (proc.getSlot() >= 0)
            fixLabel.setText ("Active fixes: " + bus.slots[(size_t) proc.getSlot()].readFix().summary(), juce::dontSendNotification);

        const auto adv = bus.adviceFor (proc.getSlot()).joinIntoString ("\n\n");
        if (adv != lastTrackAdvice)
        {
            lastTrackAdvice = adv;
            trackAdviceBox.setText (adv.isEmpty() ? "No issues reported for this track (yet). Run Listen on the Master instance." : adv, false);
        }
        spectrum.repaint();
    }
}

void MixPilotEditor::paint (juce::Graphics& g) { g.fillAll (colours::bg); }

void MixPilotEditor::resized()
{
    auto r = getLocalBounds().reduced (14);
    auto header = r.removeFromTop (34);
    roleBox.setBounds (header.removeFromRight (120).reduced (0, 4));
    header.removeFromRight (8);
    title.setBounds (header.removeFromLeft (130));
    subtitle.setBounds (header);
    r.removeFromTop (8);

    if (proc.isMasterRole())
    {
        auto controls = r.removeFromTop (30);
        genreLabel.setBounds (controls.removeFromLeft (48));
        genreBox.setBounds (controls.removeFromLeft (170).reduced (0, 2));
        controls.removeFromLeft (16);
        amountLabel.setBounds (controls.removeFromLeft (74));
        amountSlider.setBounds (controls.removeFromLeft (200));
        controls.removeFromLeft (12);
        masterOnBtn.setBounds (controls.removeFromLeft (140));
        monoBassBtn.setBounds (controls.removeFromLeft (110));
        r.removeFromTop (8);

        auto buttons = r.removeFromTop (32);
        for (auto* b : { &listenBtn, &applyBtn, &clearBtn, &copyBtn }) { b->setBounds (buttons.removeFromLeft (120)); buttons.removeFromLeft (8); }
        statusLabel.setBounds (buttons);
        meterLabel.setBounds (r.removeFromTop (24));
        r.removeFromTop (4);

        auto left = r.removeFromLeft (r.getWidth() / 2 - 6);
        r.removeFromLeft (12);
        balanceTitle.setBounds (left.removeFromTop (20));
        regionChart.setBounds (left.removeFromTop (left.getHeight() / 2 - 10));
        left.removeFromTop (8);
        tracksTitle.setBounds (left.removeFromTop (22));
        trackList.setBounds (left);
        adviceTitle.setBounds (r.removeFromTop (20));
        adviceBox.setBounds (r);
    }
    else
    {
        auto row = r.removeFromTop (30);
        categoryLabel.setBounds (row.removeFromLeft (76));
        categoryBox.setBounds (row.removeFromLeft (190).reduced (0, 2));
        row.removeFromLeft (20);
        nameLabel.setBounds (row.removeFromLeft (110));
        nameEditor.setBounds (row.removeFromLeft (220).reduced (0, 2));
        r.removeFromTop (6);
        auto row2 = r.removeFromTop (26);
        fixesBtn.setBounds (row2.removeFromLeft (280));
        linkLabel.setBounds (row2);
        fixLabel.setBounds (r.removeFromTop (24));
        r.removeFromTop (6);
        spectrum.setBounds (r.removeFromTop (200));
        r.removeFromTop (10);
        trackAdviceTitle.setBounds (r.removeFromTop (22));
        trackAdviceBox.setBounds (r);
    }
}
