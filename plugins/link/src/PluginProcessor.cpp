#include "PluginProcessor.h"

#include <nuvo/analysis/SampleHints.h>
#include <nuvo/analysis/rk/KeyTypes.h>

#include "PluginEditor.h"

namespace nuvocrate
{
juce::AudioProcessor::BusesProperties LinkProcessor::buses()
{
    auto b = BusesProperties()
                 .withInput("Input", juce::AudioChannelSet::stereo(), true)
                 .withOutput("Output", juce::AudioChannelSet::stereo(), true);
    for (const char* name : { "Layer A", "Layer B", "Layer C", "Layer D" })
        b = b.withOutput(name, juce::AudioChannelSet::stereo(), false);
    return b;
}

namespace
{
link::SessionKey keyFromIndex(int k, const juce::String& source)
{
    link::SessionKey out;
    if (k < 0)
        return out;
    out.tonic = rk::keyTonic(k);
    out.minor = rk::keyIsMinor(k);
    out.name = rk::keyLongName(k);
    out.camelot = rk::camelotCode(k);
    out.confidence = 1.0;
    out.source = source;
    return out;
}
} // namespace

LinkProcessor::LinkProcessor() : juce::AudioProcessor(buses())
{
    // Reported from the start, not only from prepareToPlay: a host that reads a plugin's latency once, when it is made
    // (Ableton Live has done so with VST3s), would otherwise take 0 and play the app's audio late by the latency.
    // 2048 is what prepareToPlay sets for any block up to 1024.
    setLatencySamples(latency);
    addParameter(syncParam = new juce::AudioParameterFloat(juce::ParameterID { "sync", 1 }, "Sync",
                                                           juce::NormalisableRange<float>(static_cast<float>(-maxSyncMs), static_cast<float>(maxSyncMs), 0.1f),
                                                           0.0f, juce::AudioParameterFloatAttributes().withLabel("ms")));
    addParameter(inputParam = new juce::AudioParameterBool(juce::ParameterID { "input", 1 }, "Input", true));
    startTimerHz(4);
}

LinkProcessor::~LinkProcessor()
{
    *alive = false;
    stopTimer();
    ring.close();
    ringFile.deleteFile();
}

bool LinkProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto main = layouts.getMainOutputChannelSet();
    if (main != juce::AudioChannelSet::stereo() && main != juce::AudioChannelSet::mono())
        return false;
    const auto in = layouts.getMainInputChannelSet();
    if (! in.isDisabled() && in != juce::AudioChannelSet::stereo() && in != juce::AudioChannelSet::mono())
        return false;
    for (int i = 1; i < layouts.outputBuses.size(); ++i)
        if (! layouts.outputBuses[i].isDisabled() && layouts.outputBuses[i] != juce::AudioChannelSet::stereo())
            return false;
    return true;
}

void LinkProcessor::makeRing(double sampleRate, int maxBlock)
{
    // Enough lead for the app's render thread (it wakes every millisecond) and the largest block.
    latency = juce::jmax(2048, static_cast<int>(juce::nextPowerOfTwo(2 * juce::jmax(64, maxBlock))));
    ring.close();
    ringFile.deleteFile();
    ringFile = link::ringFolder().getChildFile(instanceId + ".ncring");
    const auto e = epoch.load() + 1;
    const int capacity = static_cast<int>(juce::nextPowerOfTwo(juce::jmax(link::defaultCapacity, 4 * (latency + maxBlock))));
    if (ring.create(ringFile, sampleRate, latency, maxBlock, e, capacity))
        epoch = e;
    frame = 0;
    wroteOnce = false;
}

void LinkProcessor::prepareToPlay(double sampleRate, int maximumBlockSize)
{
    makeRing(sampleRate, maximumBlockSize);
    setLatencySamples(latency);
    delay.setSize(2, latency + maximumBlockSize + 1);
    delay.clear();
    delayPos = 0;
    scratchL.assign(static_cast<std::size_t>(maximumBlockSize), 0.0f);
    scratchR.assign(static_cast<std::size_t>(maximumBlockSize), 0.0f);
    listen.prepare(sampleRate);
    client.sendHelloAgain();
}

void LinkProcessor::releaseResources() {}

void LinkProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    if (n == 0)
        return;
    if (n > static_cast<int>(scratchL.size()))
    {
        // A host that broke its promise of maxBlock: grow (rare, allocation on the audio thread accepted).
        scratchL.resize(static_cast<std::size_t>(n));
        scratchR.resize(static_cast<std::size_t>(n));
        delay.setSize(2, latency + n + 1, true, true);
    }
    const int inChannels = getMainBusNumInputChannels();
    const int mainOut = getMainBusNumOutputChannels();

    // ---- Transport into the ring ----
    link::Snapshot s;
    s.frame = frame;
    s.numSamples = n;
    s.wallMs = juce::Time::getMillisecondCounterHiRes();
    if (isNonRealtime())
        s.flags |= link::nonRealtime;
    if (auto* head = getPlayHead())
        if (const auto pos = head->getPosition())
        {
            if (pos->getIsPlaying())
                s.flags |= link::playing;
            if (pos->getIsRecording())
                s.flags |= link::recording;
            if (pos->getIsLooping())
                s.flags |= link::looping;
            if (const auto ppq = pos->getPpqPosition())
            {
                s.ppq = *ppq;
                s.flags |= link::hasPpq;
            }
            if (const auto bpm = pos->getBpm())
                s.bpm = *bpm;
            if (const auto bar = pos->getPpqPositionOfLastBarStart())
            {
                s.barStartPpq = *bar;
                s.flags |= link::hasBar;
            }
            if (const auto sig = pos->getTimeSignature())
            {
                s.numerator = sig->numerator;
                s.denominator = sig->denominator;
            }
        }
    if (ring.isOpen())
    {
        ring.setSyncOffset(std::llround(syncParam->get() * 0.001 * getSampleRate()));
        ring.publishSnapshot(s);
    }
    lastPlaying = s.isPlaying();
    lastBpm = s.bpm;
    lastPpq = s.ppq;
    lastNumerator = s.numerator;
    lastNonRealtime = isNonRealtime();

    // ---- LISTEN (the track's audio as it comes in) ----
    if (listenOn.load() && inChannels > 0)
        listen.push(buffer, inChannels, n);

    // ---- The input, delayed by the latency we report ----
    const int dlen = delay.getNumSamples();
    for (int c = 0; c < 2; ++c)
    {
        const int src = juce::jmin(c, juce::jmax(0, inChannels - 1));
        auto* d = delay.getWritePointer(c);
        int w = delayPos;
        for (int i = 0; i < n; ++i)
        {
            d[w] = inChannels > 0 ? buffer.getReadPointer(src)[i] : 0.0f;
            w = w + 1 == dlen ? 0 : w + 1;
        }
    }
    const int readStart = (delayPos - latency + dlen) % dlen;
    delayPos = (delayPos + n) % dlen;

    // ---- The app's audio for these frames ----
    bool got = false;
    if (ring.isOpen())
    {
        got = ring.read(frame, n, outputIndex.load(), scratchL.data(), scratchR.data());
        // A bounce runs faster than real time: give the app time to catch up rather than leave gaps.
        if (! got && isNonRealtime() && ring.appAttached())
            for (int tries = 0; tries < 500 && ! got; ++tries)
            {
                juce::Thread::sleep(1);
                got = ring.read(frame, n, outputIndex.load(), scratchL.data(), scratchR.data());
            }
        if (got)
            wroteOnce = true;
        else if (ring.appAttached() && wroteOnce.load())
            ring.countUnderrun();
    }
    if (! got)
    {
        std::fill_n(scratchL.begin(), n, 0.0f);
        std::fill_n(scratchR.begin(), n, 0.0f);
    }

    // Main out: the app's audio plus (INPUT) the delayed track.
    const bool pass = inputParam->get();
    float peakL = 0.0f, peakR = 0.0f;
    for (int c = 0; c < mainOut; ++c)
    {
        auto* out = buffer.getWritePointer(c);
        const auto* app = (c == 0 || mainOut == 1) ? scratchL.data() : scratchR.data();
        const auto* d = delay.getReadPointer(juce::jmin(c, 1));
        int r = readStart;
        for (int i = 0; i < n; ++i)
        {
            float v = mainOut == 1 ? 0.5f * (scratchL[static_cast<std::size_t>(i)] + scratchR[static_cast<std::size_t>(i)]) : app[i];
            if (pass)
                v += d[r];
            out[i] = v;
            r = r + 1 == dlen ? 0 : r + 1;
        }
    }
    for (int i = 0; i < n; ++i)
    {
        peakL = std::max(peakL, std::abs(scratchL[static_cast<std::size_t>(i)]));
        peakR = std::max(peakR, std::abs(scratchR[static_cast<std::size_t>(i)]));
    }
    levelL = std::max(peakL, levelL.load() * 0.85f);
    levelR = std::max(peakR, levelR.load() * 0.85f);

    // Aux outs: layers A-D, each on its own pair.
    for (int bus = 1; bus < getBusCount(false); ++bus)
    {
        if (! getBus(false, bus)->isEnabled())
            continue;
        auto aux = getBusBuffer(buffer, false, bus);
        aux.clear();
        if (! auxOn.load() || ! ring.isOpen() || aux.getNumChannels() < 2)
            continue;
        if (! ring.read(frame, n, bus, aux.getWritePointer(0), aux.getWritePointer(1)))
            aux.clear();
    }
    // Channels past the main output and the enabled aux buses (a host's spare inputs) stay silent.
    for (int c = getTotalNumOutputChannels(); c < buffer.getNumChannels(); ++c)
        buffer.clear(c, 0, n);

    if (ring.isOpen())
        ring.markRead(frame + n);
    frame += n;
}

// ---- Settings, state -------------------------------------------------------------------------------------------------
LinkProcessor::Settings LinkProcessor::settings() const
{
    Settings s;
    {
        const juce::SpinLock::ScopedLockType sl(settingsLock);
        s = current;
    }
    s.syncMs = syncParam->get(); // the parameters are the truth (the host may have set them)
    s.passInput = inputParam->get();
    return s;
}

void LinkProcessor::setSettings(const Settings& s)
{
    bool roleChanged = false;
    {
        const juce::SpinLock::ScopedLockType sl(settingsLock);
        roleChanged = s.role != current.role;
        current = s;
    }
    outputIndex = juce::jlimit(0, link::numOutputs - 1, s.output);
    auxOn = s.aux;
    if (s.passInput != inputParam->get())
    {
        inputParam->beginChangeGesture(); // one step, so a DAW recording automation takes it
        *inputParam = s.passInput;        // tells the host
        inputParam->endChangeGesture();
    }
    if (const auto ms = static_cast<float>(juce::jlimit(-maxSyncMs, maxSyncMs, s.syncMs)); std::abs(ms - syncParam->get()) > 1.0e-4f)
        *syncParam = ms; // tells the host
    listenOn = s.keySource == link::keySources::listen;
    sendState();
    juce::ignoreUnused(roleChanged);
    timerCallback();
}

void LinkProcessor::sendState()
{
    const auto s = settings();
    auto m = link::makeMessage("state");
    auto* o = m.getDynamicObject();
    o->setProperty("role", s.role);
    o->setProperty("output", link::outputs::names[s.output]);
    o->setProperty("aux", s.aux);
    o->setProperty("keySource", s.keySource);
    {
        const juce::SpinLock::ScopedLockType sl(keyLock);
        o->setProperty("track", trackName);
    }
    client.send(m);
}

juce::var LinkProcessor::helloMessage()
{
    const auto s = settings();
    auto m = link::makeMessage("hello");
    auto* o = m.getDynamicObject();
    o->setProperty("proto", link::protocolVersion);
    o->setProperty("instance", instanceId);
    o->setProperty("ring", ringFile.getFullPathName());
    o->setProperty("epoch", epoch.load());
    o->setProperty("sampleRate", getSampleRate());
    o->setProperty("latency", latency);
    o->setProperty("maxBlock", getBlockSize());
    o->setProperty("host", juce::PluginHostType().getHostDescription());
    {
        const juce::SpinLock::ScopedLockType sl(keyLock);
        o->setProperty("track", trackName);
        o->setProperty("key", sentKey.toVar());
    }
    o->setProperty("role", s.role);
    o->setProperty("output", link::outputs::names[s.output]);
    o->setProperty("aux", s.aux);
    o->setProperty("keySource", s.keySource);
    return m;
}

void LinkProcessor::updateTrackProperties(const TrackProperties& properties)
{
    const auto name = properties.name.value_or(juce::String());
    juce::MessageManager::callAsync([this, name, flag = alive] {
        if (! flag->load())
            return;
        {
            const juce::SpinLock::ScopedLockType sl(keyLock);
            trackName = name;
        }
        sendState();
        timerCallback();
    });
}

void LinkProcessor::timerCallback()
{
    const auto s = settings();
    juce::String track;
    link::SessionKey previous;
    {
        const juce::SpinLock::ScopedLockType sl(keyLock);
        track = trackName;
        previous = sentKey;
    }
    link::SessionKey k;
    if (s.locked)
        k = previous;
    else if (s.keySource == link::keySources::manual)
        k = keyFromIndex(s.manualKey, link::keySources::manual);
    else if (s.keySource == link::keySources::trackName)
    {
        const auto hints = nuvo::analysis::parseHints(track, {});
        if (hints.key)
            k = keyFromIndex(rk::keyIndex(hints.key->tonic, hints.key->minor), link::keySources::trackName);
    }
    else
        k = listen.key();
    k.locked = s.locked;
    if (! (k == previous))
    {
        {
            const juce::SpinLock::ScopedLockType sl(keyLock);
            sentKey = k;
        }
        auto m = k.toVar();
        m.getDynamicObject()->setProperty("type", "key");
        client.send(m);
    }
    if (track != sentTrackName)
    {
        sentTrackName = track;
        sendState();
    }
}

LinkProcessor::Status LinkProcessor::status() const
{
    Status st;
    st.appRunning = client.connected();
    st.attached = ring.isOpen() && ring.appAttached();
    st.session = client.assignedRole() == link::roles::session;
    st.playing = lastPlaying;
    st.bpm = lastBpm;
    st.ppq = lastPpq;
    st.numerator = lastNumerator;
    {
        const juce::SpinLock::ScopedLockType sl(keyLock);
        st.key = sentKey;
        st.trackName = trackName;
    }
    st.listenProgress = listen.progress();
    st.nowPlaying = client.nowPlaying();
    st.latency = latency;
    st.sampleRate = getSampleRate();
    st.underruns = ring.isOpen() ? ring.underruns() : 0;
    st.nonRealtime = lastNonRealtime;
    st.levelL = levelL;
    st.levelR = levelR;
    return st;
}

bool LinkProcessor::openApp()
{
    const auto path = link::appLocationFile().loadFileAsString().trim();
    const juce::File app(path);
    return path.isNotEmpty() && app.exists() && app.startAsProcess(); // a file on Windows, an .app bundle on macOS
}

void LinkProcessor::getStateInformation(juce::MemoryBlock& dest)
{
    const auto s = settings();
    juce::ValueTree v("NuvoCrateLink");
    v.setProperty("role", s.role, nullptr);
    v.setProperty("output", s.output, nullptr);
    v.setProperty("aux", s.aux, nullptr);
    v.setProperty("keySource", s.keySource, nullptr);
    v.setProperty("manualKey", s.manualKey, nullptr);
    v.setProperty("locked", s.locked, nullptr);
    {
        const juce::SpinLock::ScopedLockType sl(keyLock);
        v.setProperty("lockedKey", juce::JSON::toString(sentKey.toVar(), true), nullptr);
    }
    v.setProperty("passInput", s.passInput, nullptr);
    v.setProperty("syncMs", s.syncMs, nullptr);
    juce::MemoryOutputStream out(dest, false);
    v.writeToStream(out);
}

void LinkProcessor::setStateInformation(const void* data, int size)
{
    const auto v = juce::ValueTree::readFromData(data, static_cast<std::size_t>(size));
    if (! v.hasType("NuvoCrateLink"))
        return;
    Settings s;
    s.role = v.getProperty("role", link::roles::automatic).toString();
    s.output = juce::jlimit(0, 4, static_cast<int>(v.getProperty("output", 0)));
    s.aux = v.getProperty("aux", false);
    s.keySource = v.getProperty("keySource", link::keySources::listen).toString();
    s.manualKey = v.getProperty("manualKey", -1);
    s.locked = v.getProperty("locked", false);
    s.passInput = v.getProperty("passInput", true);
    s.syncMs = juce::jlimit(-maxSyncMs, maxSyncMs, static_cast<double>(v.getProperty("syncMs", 0.0)));
    if (s.locked)
    {
        const juce::SpinLock::ScopedLockType sl(keyLock);
        sentKey = link::SessionKey::fromVar(juce::JSON::parse(v.getProperty("lockedKey", {}).toString()));
    }
    setSettings(s);
    client.sendHelloAgain();
}

juce::AudioProcessorEditor* LinkProcessor::createEditor() { return new LinkEditor(*this); }
} // namespace nuvocrate

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new nuvocrate::LinkProcessor(); }
