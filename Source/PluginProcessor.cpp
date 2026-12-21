#include "PluginProcessor.h"
#include "PluginEditor.h"

using namespace mp;

static juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { "role", 1 }, "Role", StringArray { "Track", "Master" }, 0));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { "category", 1 }, "Track type", categoryNames(), (int) Category::Other));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { "genre", 1 }, "Genre", genreNames(), 0));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { "amount", 1 }, "Fix amount", NormalisableRange<float> (0.0f, 100.0f, 1.0f), 75.0f,
                                                  AudioParameterFloatAttributes().withLabel ("%")));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "fixes", 1 }, "Apply fixes on this track", true));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "masterOn", 1 }, "Mastering chain", false));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "monoBass", 1 }, "Mono bass on master", true));
    return l;
}

MixPilotProcessor::MixPilotProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createLayout())
{
    roleParam     = apvts.getRawParameterValue ("role");
    categoryParam = apvts.getRawParameterValue ("category");
    genreParam    = apvts.getRawParameterValue ("genre");
    amountParam   = apvts.getRawParameterValue ("amount");
    fixesParam    = apvts.getRawParameterValue ("fixes");
    masterOnParam = apvts.getRawParameterValue ("masterOn");
    monoBassParam = apvts.getRawParameterValue ("monoBass");

    slot = MixBus::get().acquire();
    if (slot >= 0) analyzer.setSlot (&MixBus::get().slots[(size_t) slot]);
    startTimerHz (10);
}

MixPilotProcessor::~MixPilotProcessor()
{
    stopTimer();
    auto& bus = MixBus::get();
    if (listeningOwner) bus.learning = false;
    analyzer.setSlot (nullptr);
    bus.release (slot);
}

bool MixPilotProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    return layouts.getMainInputChannelSet() == out;
}

void MixPilotProcessor::prepareToPlay (double sr, int)
{
    sampleRate = sr;
    analyzer.prepare (sr);
    outMeter.prepare (sr);
    corrector.prepare (sr);
    chain.prepare (sr);
    pushMasterSettings();
}

void MixPilotProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    for (int c = getTotalNumInputChannels(); c < getTotalNumOutputChannels(); ++c)
        buffer.clear (c, 0, buffer.getNumSamples());

    auto& bus = MixBus::get();
    const auto gen = bus.learnGeneration.load();
    if (gen != seenGeneration) { analyzer.resetLearn(); outMeter.resetLearn(); seenGeneration = gen; }
    const bool learning = bus.learning.load();

    analyzer.process (buffer, learning);   // always analyse the *unprocessed* input

    if (isMasterRole())
    {
        if (settingsDirty.exchange (false))
        {
            const juce::SpinLock::ScopedTryLockType lock (settingsLock);
            if (lock.isLocked()) chain.setSettings (pendingSettings);
            else settingsDirty = true;
        }
        if (masterOnParam->load() > 0.5f) chain.process (buffer);
        outMeter.process (buffer, learning);
    }
    else if (slot >= 0)
    {
        corrector.update (bus.slots[(size_t) slot], trackAmount.load() / 100.0f);
        if (fixesParam->load() > 0.5f) corrector.process (buffer);
    }
}

//==============================================================================
const GenreProfile& MixPilotProcessor::genre() const
{
    return genres()[(size_t) juce::jlimit (0, (int) genres().size() - 1, (int) genreParam->load())];
}

bool MixPilotProcessor::anotherMasterExists() const
{
    const int m = MixBus::get().masterSlot.load();
    return m >= 0 && m != slot;
}

juce::String MixPilotProcessor::getDisplayName() const
{
    if (userName.isNotEmpty()) return userName;
    if (hostName.isNotEmpty()) return hostName;
    return "Track " + juce::String (slot + 1);
}

void MixPilotProcessor::setUserName (const juce::String& n)
{
    userName = n.trim();
    if (slot >= 0) MixBus::get().slots[(size_t) slot].setName (getDisplayName());
}

void MixPilotProcessor::updateTrackProperties (const TrackProperties& p)
{
    juce::MessageManager::callAsync ([safe = juce::WeakReference<MixPilotProcessor> (this), n = p.name]
    {
        if (auto* proc = safe.get())
        {
            proc->hostName = n;
            if (proc->slot >= 0) MixBus::get().slots[(size_t) proc->slot].setName (proc->getDisplayName());
        }
    });
}

//==============================================================================
void MixPilotProcessor::timerCallback()
{
    if (slot < 0) return;
    auto& bus = MixBus::get();
    auto& s = bus.slots[(size_t) slot];

    if (isMasterRole())
    {
        int none = -1;
        if (bus.masterSlot.load() < 0) bus.fixAmount = amountParam->load();   // publish before claiming the role
        bus.masterSlot.compare_exchange_strong (none, slot);
        s.isMaster = bus.masterSlot.load() == slot;
        outShortLufs = outMeter.shortTermLufs.load();
        if (s.isMaster) { bus.genre = (int) genreParam->load(); bus.fixAmount = amountParam->load(); }

        const int g = (int) genreParam->load(), mono = monoBassParam->load() > 0.5f ? 1 : 0;
        const float amt = amountParam->load();
        if (g != lastGenre || mono != lastMonoBass || std::abs (amt - lastAmount) > 0.01f)
        {
            lastGenre = g; lastMonoBass = mono; lastAmount = amt;
            pushMasterSettings();
        }
    }
    else
    {
        int me = slot;
        bus.masterSlot.compare_exchange_strong (me, -1);
        s.isMaster = false;
        if (bus.masterSlot.load() >= 0) trackAmount = bus.fixAmount.load();
    }

    s.category = (int) categoryParam->load();
    s.setName (getDisplayName());
    const int blocks = analyzer.loudness.learnedBlocks();
    if (blocks != lastLearnedBlocks) { lastLearnedBlocks = blocks; s.learnLufs = (float) analyzer.loudness.integratedLufs(); }

    if (analysisDueMs > 0 && juce::Time::currentTimeMillis() >= analysisDueMs)
    {
        analysisDueMs = 0;
        runAnalysis();
    }
}

void MixPilotProcessor::startListening()
{
    auto& bus = MixBus::get();
    for (auto& s : bus.slots) if (s.inUse) s.clearLearned();
    bus.learnGeneration.fetch_add (1);
    bus.learning = true;
    listeningOwner = true;
    masteringWasOnDuringListen = masterOnParam->load() > 0.5f;
    listenStartMs = juce::Time::currentTimeMillis();
}

double MixPilotProcessor::listeningSeconds() const
{
    return isListening() ? (double) (juce::Time::currentTimeMillis() - listenStartMs) / 1000.0 : 0.0;
}

void MixPilotProcessor::stopListening()
{
    auto& bus = MixBus::get();
    // runAnalysis is delayed a little so every instance can publish its final loudness
    bus.learning = false;
    listeningOwner = false;
    analysisDueMs = juce::Time::currentTimeMillis() + 350;
}

void MixPilotProcessor::runAnalysis()
{
    auto& bus = MixBus::get();
    std::vector<TrackSnapshot> tracks;

    for (int i = 0; i < MixBus::kMaxSlots; ++i)
    {
        auto& s = bus.slots[(size_t) i];
        if (! s.inUse || s.isMaster || i == slot) continue;
        const double frames = s.learnTotalFrames.load();
        if (frames <= 0) continue;

        TrackSnapshot t;
        t.slot = i;
        t.name = s.getName();
        t.cat = (Category) juce::jlimit (0, kNumCategories - 1, s.category.load());
        for (int b = 0; b < kNumBands; ++b) { t.band[(size_t) b] = s.learnBandSum[(size_t) b].load() / frames; t.total += t.band[(size_t) b]; }
        t.lufs = s.learnLufs.load();
        t.peakDb = s.learnPeakDb.load();
        const double lm = s.lowMidPow.load(), ls = s.lowSidePow.load();
        t.lowSideRatio = (lm + ls) > 1.0e-9 ? ls / (lm + ls) : 0.0;
        const double ll = s.sumLL.load(), rr = s.sumRR.load();
        t.correlation = (ll > 1.0e-9 && rr > 1.0e-9) ? s.sumLR.load() / std::sqrt (ll * rr) : 1.0;
        tracks.push_back (t);
    }

    MixSnapshot mix;
    auto& me = bus.slots[(size_t) slot];
    const double frames = me.learnTotalFrames.load();
    double sum = 0;
    if (frames > 0)
        for (int b = 0; b < kNumBands; ++b) { mix.band[(size_t) b] = me.learnBandSum[(size_t) b].load() / frames; sum += mix.band[(size_t) b]; }
    mix.hasBands = sum > 0;
    mix.lufsIn = analyzer.loudness.integratedLufs();
    mix.lufsOut = outMeter.integratedLufs();
    mix.peakDb = me.learnPeakDb.load();
    const double ll = me.sumLL.load(), rr = me.sumRR.load();
    mix.correlation = (ll > 1.0e-9 && rr > 1.0e-9) ? me.sumLR.load() / std::sqrt (ll * rr) : 1.0;

    report = MixAdvisor::analyse (genre(), tracks, mix, masterInGainDb, masteringWasOnDuringListen.load());
    applied = false;

    {
        std::lock_guard<std::mutex> l (bus.adviceMutex);
        bus.adviceBySlot.clear();
        for (auto& a : report.advice)
            if (a.slot >= 0) bus.adviceBySlot[a.slot].add (a.text);
    }
    if (onReportChanged) onReportChanged();
}

void MixPilotProcessor::applyFixes()
{
    if (! report.valid) return;
    auto& bus = MixBus::get();
    for (auto& [i, fix] : report.trackFixes)
        if (bus.slots[(size_t) i].inUse && ! bus.slots[(size_t) i].isMaster)
            bus.slots[(size_t) i].writeFix (fix);

    masterEqDb = report.masterEqDb;
    if (std::abs (report.masterInGainDb) > 1.0e-4f) masterInGainDb = report.masterInGainDb;
    pushMasterSettings();
    if (auto* p = apvts.getParameter ("masterOn")) p->setValueNotifyingHost (1.0f);
    applied = true;
}

void MixPilotProcessor::clearFixes()
{
    auto& bus = MixBus::get();
    for (int i = 0; i < MixBus::kMaxSlots; ++i)
        if (bus.slots[(size_t) i].inUse && i != slot) bus.slots[(size_t) i].writeFix ({});
    masterEqDb.fill (0.0f);
    masterInGainDb = 0.0f;
    pushMasterSettings();
    applied = false;
}

MasterChain::Settings MixPilotProcessor::getMasterSettings() const
{
    const auto& g = genre();
    const float amt = amountParam->load() / 100.0f;
    MasterChain::Settings st;
    for (size_t k = 0; k < kNumRegions; ++k) st.eqDb[k] = masterEqDb[k] * amt;
    st.inGainDb = masterInGainDb;
    st.compThresh = g.compThreshDb;
    st.compRatio = 1.0f + (g.compRatio - 1.0f) * amt;
    st.attackMs = g.compAttackMs;
    st.releaseMs = g.compReleaseMs;
    st.ceilingDb = g.ceilingDb;
    st.monoHz = monoBassParam->load() > 0.5f ? g.monoBelowHz : 0.0f;
    return st;
}

void MixPilotProcessor::pushMasterSettings()
{
    const auto st = getMasterSettings();
    {
        const juce::SpinLock::ScopedLockType lock (settingsLock);
        pendingSettings = st;
    }
    settingsDirty = true;
}

//==============================================================================
void MixPilotProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = apvts.copyState();
    juce::ValueTree extra ("MixPilot");
    extra.setProperty ("userName", userName, nullptr);
    extra.setProperty ("trackAmount", trackAmount.load(), nullptr);
    if (slot >= 0)
    {
        float a[kFixFloats];
        fixToArray (MixBus::get().slots[(size_t) slot].readFix(), a);
        for (int i = 0; i < kFixFloats; ++i) extra.setProperty ("f" + juce::String (i), a[i], nullptr);
    }
    for (size_t k = 0; k < kNumRegions; ++k) extra.setProperty ("m" + juce::String ((int) k), masterEqDb[k], nullptr);
    extra.setProperty ("mg", masterInGainDb, nullptr);
    state.removeChild (state.getChildWithName ("MixPilot"), nullptr);
    state.appendChild (extra, nullptr);
    if (auto xml = state.createXml()) copyXmlToBinary (*xml, dest);
}

void MixPilotProcessor::setStateInformation (const void* data, int size)
{
    auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr) return;
    auto state = juce::ValueTree::fromXml (*xml);
    if (! state.isValid()) return;
    apvts.replaceState (state);

    auto extra = state.getChildWithName ("MixPilot");
    if (extra.isValid())
    {
        userName = extra.getProperty ("userName").toString();
        trackAmount = juce::jlimit (0.0f, 100.0f, (float) extra.getProperty ("trackAmount", 75.0f));
        if (slot >= 0)
        {
            float a[kFixFloats];
            for (int i = 0; i < kFixFloats; ++i) a[i] = (float) extra.getProperty ("f" + juce::String (i), 0.0f);
            MixBus::get().slots[(size_t) slot].writeFix (fixFromArray (a));
        }
        for (size_t k = 0; k < kNumRegions; ++k) masterEqDb[k] = (float) extra.getProperty ("m" + juce::String ((int) k), 0.0f);
        masterInGainDb = (float) extra.getProperty ("mg", 0.0f);
    }
    pushMasterSettings();
}

juce::AudioProcessorEditor* MixPilotProcessor::createEditor() { return new MixPilotEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MixPilotProcessor(); }
