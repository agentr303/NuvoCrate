#include "Session.h"

#include <nuvo/analysis/Loudness.h>

#include <nuvo/analysis/SampleFile.h>
#include <nuvo/analysis/rk/KeyTypes.h>

namespace nuvocrate
{
juce::var Settings::toVar() const
{
    auto* o = new juce::DynamicObject();
    o->setProperty("bpm", bpm);
    o->setProperty("key", key);
    o->setProperty("pinnedKey", pinnedKey);
    o->setProperty("syncTempo", syncTempo);
    o->setProperty("followKey", followKey);
    o->setProperty("monitorInApp", monitorInApp);
    o->setProperty("levelMatch", levelMatch);
    o->setProperty("startAtFirstSound", startAtFirstSound);
    o->setProperty("quantise", quantise);
    o->setProperty("tempoRangeLow", tempoRangeLow);
    o->setProperty("layerBars", layerBars);
    o->setProperty("look", look);
    o->setProperty("sourcesWidth", sourcesWidth);
    o->setProperty("inspectorWidth", inspectorWidth);
    o->setProperty("dragFolder", dragFolder.getFullPathName());
    o->setProperty("audioDevice", audioDeviceXml);
    o->setProperty("lastFilter", lastFilter);
    return juce::var(o);
}

Settings Settings::fromVar(const juce::var& v)
{
    Settings s;
    if (! v.isObject())
        return s;
    s.bpm = juce::jlimit(20.0, 999.0, static_cast<double>(v.getProperty("bpm", 120.0)));
    s.key = v.getProperty("key", -1);
    s.pinnedKey = v.getProperty("pinnedKey", -1);
    s.syncTempo = v.getProperty("syncTempo", true);
    s.followKey = v.getProperty("followKey", true);
    s.monitorInApp = v.getProperty("monitorInApp", false);
    s.levelMatch = v.getProperty("levelMatch", true);
    s.startAtFirstSound = v.getProperty("startAtFirstSound", true);
    s.quantise = juce::jlimit(0, 2, static_cast<int>(v.getProperty("quantise", 2)));
    s.tempoRangeLow = juce::jlimit(60.0, 120.0, static_cast<double>(v.getProperty("tempoRangeLow", 88.0)));
    s.layerBars = juce::jlimit(1, 16, static_cast<int>(v.getProperty("layerBars", 4)));
    s.look = juce::jlimit(0, 2, static_cast<int>(v.getProperty("look", 1)));
    s.sourcesWidth = juce::jlimit(160, 900, static_cast<int>(v.getProperty("sourcesWidth", 236)));
    s.inspectorWidth = juce::jlimit(200, 900, static_cast<int>(v.getProperty("inspectorWidth", 286)));
    const auto drag = v.getProperty("dragFolder", {}).toString();
    if (juce::File::isAbsolutePath(drag))
        s.dragFolder = juce::File(drag);
    s.audioDeviceXml = v.getProperty("audioDevice", {}).toString();
    s.lastFilter = v.getProperty("lastFilter", {}).toString();
    return s;
}

std::shared_ptr<const SourceAudio> loadSource(juce::AudioFormatManager& formats, const SampleRow& row, bool startAtFirstSound)
{
    if (! row.online || ! row.file.existsAsFile())
        return nullptr;
    auto decoded = nuvo::analysis::decodeSample(formats, row.file, 600.0);
    if (! decoded.ok)
        return nullptr;
    auto s = std::make_shared<SourceAudio>();
    s->audio = std::move(decoded.audio);
    s->rate = decoded.sampleRate;
    s->type = row.type;
    s->kind = row.kind;
    if (row.type == 2 && row.bpm > 0.0)
    {
        s->bpm = row.bpm;
        s->beats = row.bars > 0.0 ? row.bars * 4.0 : std::round(row.duration * row.bpm / 60.0);
    }
    s->key = row.key;
    s->camelot = row.camelot;
    s->rootMidi = row.rootMidi;
    s->chord = row.chord;
    s->name = row.name;
    s->sampleId = row.id;

    // A one-shot starts at its first sound (a loop keeps its start: it is placed on the DAW's bar). The cut has a
    // short fade in, over the preroll, so it can't click.
    if (startAtFirstSound && s->bpm <= 0.0)
    {
        const int head = nuvo::analysis::firstSoundSample(s->audio, s->rate);
        const int total = s->audio.getNumSamples();
        if (head > 0 && head < total - 1)
        {
            juce::AudioBuffer<float> cut(s->audio.getNumChannels(), total - head);
            for (int c = 0; c < cut.getNumChannels(); ++c)
                cut.copyFrom(c, 0, s->audio, c, head, total - head);
            const int fade = juce::jmin(cut.getNumSamples(), static_cast<int>(std::lround(0.001 * s->rate)));
            if (fade > 1)
                cut.applyGainRamp(0, fade, 0.0f, 1.0f);
            s->audio = std::move(cut);
            s->headFraction = static_cast<double>(head) / total;
        }
    }
    s->levelGain = nuvo::analysis::levelMatchGain(nuvo::analysis::measureLoudness(s->audio, s->rate), s->bpm > 0.0);
    return s;
}

// ---------------------------------------------------------------------------------------------------------------------
Session::Session(LibraryDatabase& d, PlaybackEngine& e, LinkServer& l) : db(d), engine(e), link(l)
{
    deviceScratch.assign(link::numChannels * 4096, 0.0f);
    startTimerHz(30);
}

Session::~Session() { stopTimer(); }

juce::File Session::settingsFile() { return link::appDataFolder().getChildFile("settings.json"); }

void Session::loadSettings()
{
    current = Settings::fromVar(juce::JSON::parse(settingsFile()));
    if (current.dragFolder == juce::File())
        current.dragFolder = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("NuvoCrate/Renders");
    settingsChanged();
}

void Session::saveSettings() const
{
    settingsFile().getParentDirectory().createDirectory();
    settingsFile().replaceWithText(juce::JSON::toString(current.toVar()));
}

void Session::settingsChanged()
{
    engine.setQuantise(static_cast<Quantise>(current.quantise));
    engine.setLevelMatch(current.levelMatch);
    appBpm = current.bpm;
    update();
    saveSettings();
}

void Session::update()
{
    engine.pumpRenders();
    const auto t = link.sessionTransport();
    State s;
    s.linked = t.linked;
    s.playing = t.linked && t.playing;
    s.bpm = t.linked ? t.bpm : current.bpm;
    s.numerator = t.linked ? t.numerator : 4;
    s.host = t.host;
    s.track = t.track;
    s.underruns = t.underruns;
    s.nonRealtime = t.nonRealtime;
    s.beat = t.linked && t.playing ? t.ppq : engine.freeBeatAt(juce::Time::getMillisecondCounterHiRes(), s.bpm);

    if (current.pinnedKey >= 0)
    {
        s.key = current.pinnedKey;
        s.keySource = "pinned";
    }
    else if (t.linked && t.key.isValid())
    {
        s.key = rk::keyIndex(t.key.tonic, t.key.minor);
        s.keySource = t.key.source.isNotEmpty() ? t.key.source : juce::String("listen");
        s.keyConfidence = t.key.confidence;
    }
    else if (current.key >= 0)
    {
        s.key = current.key;
        s.keySource = "app";
    }
    if (s.key >= 0)
    {
        s.keyName = rk::keyLongName(s.key);
        s.camelot = rk::camelotCode(s.key);
    }
    if (t.linked && t.key.isValid() && current.pinnedKey < 0 && t.key.name.isNotEmpty())
        s.keyName = t.key.name; // a mode name ("D Dorian") from LISTEN

    PlaybackEngine::Target target;
    target.bpm = s.bpm;
    target.sessionKey = s.key;
    target.syncTempo = current.syncTempo;
    target.followKey = current.followKey;
    target.rate = t.linked ? t.sampleRate : deviceRate.load();
    engine.setTarget(target);
    engine.setLayerLengthBeats(current.layerBars * s.numerator);

    deviceDrives = ! t.linked;
    deviceAudible = ! t.linked || current.monitorInApp;

    const bool changed = s.linked != snapshot.linked || s.playing != snapshot.playing || std::abs(s.bpm - snapshot.bpm) > 1.0e-6
                         || s.key != snapshot.key || s.keyName != snapshot.keyName || s.keySource != snapshot.keySource
                         || s.host != snapshot.host || s.track != snapshot.track || s.underruns != snapshot.underruns
                         || s.nonRealtime != snapshot.nonRealtime;
    snapshot = s;
    if (changed && onStateChanged)
        onStateChanged();
}

// ---- Audio device ----------------------------------------------------------------------------------------------------
void Session::audioDeviceAboutToStart(juce::AudioIODevice* device)
{
    deviceRate = device->getCurrentSampleRate();
    const auto needed = static_cast<std::size_t>(link::numChannels * juce::jmax(4096, device->getCurrentBufferSizeSamples()));
    if (deviceScratch.size() < needed)
        deviceScratch.assign(needed, 0.0f);
}

void Session::audioDeviceIOCallbackWithContext(const float* const*, int, float* const* out, int numOut, int numSamples,
                                               const juce::AudioIODeviceCallbackContext&)
{
    for (int c = 0; c < numOut; ++c)
        if (out[c] != nullptr)
            juce::FloatVectorOperations::clear(out[c], numSamples);
    const int stride = static_cast<int>(deviceScratch.size()) / link::numChannels;
    if (numSamples > stride)
        return;
    std::array<float*, link::numChannels> ch {};
    for (int c = 0; c < link::numChannels; ++c)
    {
        ch[static_cast<std::size_t>(c)] = deviceScratch.data() + c * stride;
        juce::FloatVectorOperations::clear(ch[static_cast<std::size_t>(c)], numSamples);
    }
    const std::int64_t frame = deviceFrames;
    deviceFrames += numSamples;
    const bool drives = deviceDrives.load();
    if (! drives && ! deviceAudible.load())
        return;
    ClockSegment seg;
    seg.hostPlaying = false;
    seg.bpm = appBpm.load();
    if (! drives)
        seg.bpm = engine.target().bpm;
    seg.outputRate = deviceRate.load();
    seg.beatsPerFrame = seg.bpm / 60.0 / seg.outputRate;
    seg.beat = deviceClock.beatAt(frame, seg.outputRate, seg.bpm, engine.freeBeatAt(juce::Time::getMillisecondCounterHiRes(), seg.bpm));
    deviceClock.advance(frame, numSamples);
    if (! drives)
        return; // monitor-in-app while linked: the Link render owns the voices' timing (phase 2 keeps it simple)
    engine.render(seg, ch.data(), numSamples, true, true);
    if (deviceAudible.load())
        for (int c = 0; c < juce::jmin(2, numOut); ++c)
            if (out[c] != nullptr)
                juce::FloatVectorOperations::copy(out[c], ch[static_cast<std::size_t>(c)], numSamples);
}
} // namespace nuvocrate
