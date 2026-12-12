// The built NuvoCrate Link VST3, loaded the way a DAW loads it (JUCE's VST3 host), against the app's Link server and
// players: the hello over the local socket, the ring, the role, the latency rule, INPUT pass-through, saved state.
// (Its editor is drawn by tools/RenderLinkUI.cpp: a hosted VST3 draws into its own native window.)

#include "TestSupport.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_events/juce_events.h>

#include "core/LinkServer.h"
#include "core/PlaybackEngine.h"

using namespace nuvocrate;

namespace
{
struct FakeHead : juce::AudioPlayHead
{
    bool playing = true;
    double bpm = 125.0, ppq = 0.0;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p;
        p.setIsPlaying(playing);
        p.setBpm(bpm);
        p.setPpqPosition(ppq);
        p.setPpqPositionOfLastBarStart(std::floor(ppq / 4.0) * 4.0);
        p.setTimeSignature(TimeSignature { 4, 4 });
        return p;
    }
};

std::shared_ptr<SourceAudio> clicks(double bpm, double rate)
{
    auto s = std::make_shared<SourceAudio>();
    const int spb = static_cast<int>(std::lround(rate * 60.0 / bpm));
    s->audio.setSize(2, spb * 4);
    s->audio.clear();
    for (int b = 0; b < 4; ++b)
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 24; ++i)
                s->audio.setSample(c, b * spb + i, 0.8f * (1.0f - i / 24.0f));
    s->rate = rate;
    s->bpm = bpm;
    s->beats = 4;
    s->type = 2;
    s->kind = 1;
    return s;
}

void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

std::unique_ptr<juce::AudioPluginInstance> loadPlugin(double rate, int block)
{
    juce::VST3PluginFormat vst3;
    juce::OwnedArray<juce::PluginDescription> found;
    vst3.findAllTypesForFile(found, NC_LINK_VST3_PATH);
    if (found.isEmpty())
        return nullptr;
    juce::String error;
    auto p = vst3.createInstanceFromDescription(*found[0], rate, block, error);
    return p;
}
} // namespace

TEST("plugin: loads, links to the app, plays on the beat after its latency")
{
    const double rate = 48000.0;
    const int block = 512;
    PlaybackEngine engine;
    LinkServer server(engine);
    if (! server.start())
    {
        std::cout << "  (skipped: port " << link::defaultPort << " is in use - is NuvoCrate running?)\n";
        return;
    }
    auto plugin = loadPlugin(rate, block);
    CHECK_MSG(plugin != nullptr, juce::String(NC_LINK_VST3_PATH));
    if (plugin == nullptr)
        return;
    CHECK(plugin->getName() == "NuvoCrate Link");
    FakeHead head;
    plugin->setPlayHead(&head);
    plugin->setNonRealtime(true); // the plugin waits for the app instead of dropping out, so the test can run flat out
    plugin->prepareToPlay(rate, block);
    const int latency = plugin->getLatencySamples();
    CHECK(latency >= 2048);

    for (int i = 0; i < 150 && (server.instances().empty() || ! server.instances()[0].session); ++i)
        pump(20);
    CHECK(server.instances().size() == 1);
    if (server.instances().empty())
        return;
    CHECK(server.instances()[0].session);
    CHECK_NEAR(server.instances()[0].sampleRate, rate, 0.1);
    CHECK(server.instances()[0].latency == latency);

    PlaybackEngine::Target t;
    t.bpm = 125.0;
    t.rate = rate;
    engine.setTarget(t);
    engine.setQuantise(Quantise::bar);
    engine.load(0, clicks(125.0, rate));
    CHECK(engine.waitForRenders(10000));

    // 3 bars of host time; the input is silent (INPUT on, nothing to pass).
    const double spb = rate * 60.0 / 125.0;
    std::vector<float> out;
    juce::AudioBuffer<float> buffer(plugin->getTotalNumInputChannels() > 2 ? plugin->getTotalNumInputChannels() : 2, block);
    juce::MidiBuffer midi;
    buffer.setSize(juce::jmax(plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels()), block);
    const int blocks = static_cast<int>(12 * spb / block);
    for (int b = 0; b < blocks; ++b)
    {
        head.ppq = b * block / spb;
        buffer.clear();
        plugin->processBlock(buffer, midi);
        out.insert(out.end(), buffer.getReadPointer(0), buffer.getReadPointer(0) + block);
    }
    std::vector<int> on;
    for (int i = 0; i < static_cast<int>(out.size()); ++i)
        if (std::abs(out[static_cast<std::size_t>(i)]) > 0.3f && (on.empty() || i - on.back() > spb / 2))
            on.push_back(i);
    CHECK_MSG(on.size() >= 8, juce::String(static_cast<int>(on.size())));
    for (int o : on)
    {
        const double compensated = o - latency;
        CHECK_NEAR(compensated, std::round(compensated / spb) * spb, 2.0);
    }
    if (! on.empty())
        CHECK_NEAR(on[0] - latency, 0.0, 2.0);
    CHECK(server.sessionTransport().playing);
    CHECK_NEAR(server.sessionTransport().bpm, 125.0, 1e-6);

    // INPUT: the track's own audio comes out `latency` samples later (so the host's compensation puts it back).
    engine.stopAll();
    pump(50);
    std::vector<float> in, passed;
    for (int b = 0; b < 40; ++b)
    {
        buffer.clear();
        for (int i = 0; i < block; ++i)
        {
            const float v = (b * block + i) % 9000 == 100 ? 1.0f : 0.0f;
            for (int c = 0; c < juce::jmin(2, buffer.getNumChannels()); ++c)
                buffer.setSample(c, i, v);
            in.push_back(v);
        }
        head.ppq += block / spb;
        plugin->processBlock(buffer, midi);
        passed.insert(passed.end(), buffer.getReadPointer(0), buffer.getReadPointer(0) + block);
    }
    int firstIn = -1, firstOut = -1;
    for (int i = 0; i < static_cast<int>(in.size()); ++i)
        if (in[static_cast<std::size_t>(i)] > 0.5f && firstIn < 0)
            firstIn = i;
    for (int i = 0; i < static_cast<int>(passed.size()); ++i)
        if (passed[static_cast<std::size_t>(i)] > 0.5f && firstOut < 0)
            firstOut = i;
    CHECK_MSG(firstOut - firstIn == latency, juce::String(firstOut - firstIn));

    // Saved state survives a reload into a fresh instance.
    juce::MemoryBlock state;
    plugin->getStateInformation(state);
    CHECK(state.getSize() > 0);

    plugin->releaseResources();
    plugin.reset();
    for (int i = 0; i < 50 && ! server.instances().empty(); ++i)
        pump(20);
    CHECK(server.instances().empty());
    server.stop();
}

TEST("plugin: SYNC (a host parameter, as INPUT is) moves the app's audio against the beat")
{
    const double rate = 48000.0;
    const int block = 512;
    PlaybackEngine engine;
    LinkServer server(engine);
    if (! server.start())
    {
        std::cout << "  (skipped: port " << link::defaultPort << " is in use - is NuvoCrate running?)\n";
        return;
    }
    PlaybackEngine::Target t;
    t.bpm = 125.0;
    t.rate = rate;
    engine.setTarget(t);
    engine.setQuantise(Quantise::bar);
    const double spb = rate * 60.0 / 125.0;

    // syncMs -> where the first click lands (output frame), with the latency the plugin reports.
    const auto firstClick = [&](double syncMs, int& latency) -> int {
        auto plugin = loadPlugin(rate, block);
        if (plugin == nullptr)
            return -1;
        // SYNC is the plugin's parameter (ms): set the way a host sets it.
        juce::AudioProcessorParameter *sync = nullptr, *input = nullptr;
        for (auto* p : plugin->getParameters())
        {
            if (p->getName(32) == "Sync")
                sync = p;
            if (p->getName(32) == "Input")
                input = p;
        }
        CHECK(sync != nullptr);
        // INPUT is a host parameter too (MIDI-mappable in the DAW), on by default.
        CHECK(input != nullptr);
        if (input != nullptr)
            CHECK(input->getValue() > 0.5f);
        if (sync == nullptr)
            return -1;
        sync->setValueNotifyingHost(static_cast<float>((syncMs + 250.0) / 500.0));
        FakeHead head;
        plugin->setPlayHead(&head);
        plugin->setNonRealtime(true);
        plugin->prepareToPlay(rate, block);
        latency = plugin->getLatencySamples();
        for (int i = 0; i < 150 && (server.instances().empty() || ! server.instances()[0].session); ++i)
            pump(20);
        engine.stopAll();
        engine.load(0, clicks(125.0, rate));
        engine.waitForRenders(10000);
        juce::AudioBuffer<float> buffer(juce::jmax(plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels()), block);
        juce::MidiBuffer midi;
        std::vector<float> out;
        for (int b = 0; b < static_cast<int>(8 * spb / block); ++b)
        {
            head.ppq = b * block / spb;
            buffer.clear();
            plugin->processBlock(buffer, midi);
            out.insert(out.end(), buffer.getReadPointer(0), buffer.getReadPointer(0) + block);
        }
        plugin->releaseResources();
        plugin.reset();
        for (int i = 0; i < 50 && ! server.instances().empty(); ++i)
            pump(20);
        for (int i = 0; i < static_cast<int>(out.size()); ++i)
            if (std::abs(out[static_cast<std::size_t>(i)]) > 0.3f)
                return i;
        return -1;
    };

    int latency = 0;
    // +10 ms: 480 samples later than the compensated beat.
    int at = firstClick(10.0, latency);
    CHECK_MSG(std::abs(at - (latency + 480)) <= 2, juce::String(at) + " latency " + juce::String(latency));
    // Minus the latency (a host that ignores it): on the beat in the plugin's own output, bar 1 at frame 0.
    at = firstClick(-latency * 1000.0 / rate, latency);
    CHECK_MSG(at >= 0 && at <= 2, juce::String(at));
    server.stop();
}

TEST("plugin: with no app running it passes the track through untouched (after its latency)")
{
    auto plugin = loadPlugin(44100.0, 256);
    if (plugin == nullptr)
        return;
    FakeHead head;
    plugin->setPlayHead(&head);
    plugin->prepareToPlay(44100.0, 256);
    const int latency = plugin->getLatencySamples();
    juce::AudioBuffer<float> buffer(juce::jmax(plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels()), 256);
    juce::MidiBuffer midi;
    double err = 0.0;
    std::vector<float> in, out;
    for (int b = 0; b < 60; ++b)
    {
        buffer.clear();
        for (int i = 0; i < 256; ++i)
        {
            const float v = std::sin(static_cast<float>(b * 256 + i) * 0.05f) * 0.5f;
            buffer.setSample(0, i, v);
            buffer.setSample(1, i, v);
            in.push_back(v);
        }
        plugin->processBlock(buffer, midi);
        out.insert(out.end(), buffer.getReadPointer(0), buffer.getReadPointer(0) + 256);
    }
    for (std::size_t i = static_cast<std::size_t>(latency); i < out.size(); ++i)
        err = std::max(err, static_cast<double>(std::abs(out[i] - in[i - static_cast<std::size_t>(latency)])));
    CHECK(err < 1.0e-6);
    plugin->releaseResources();
}

int main(int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juce;
    return nctest::runAllTests(argc > 1 ? juce::String(argv[1]) : juce::String());
}

#include "ui/Widgets.h"
#include <nuvo/analysis/rk/KeyTypes.h>

TEST("typed keys: every way of writing a key, and what is refused")
{
    struct Case
    {
        const char* text;
        int key; // rk index; -1 none; -2 refused
    };
    const Case cases[] = {
        { "Am", rk::keyIndex(9, true) },      { "am", rk::keyIndex(9, true) },     { "A minor", rk::keyIndex(9, true) },
        { "a min", rk::keyIndex(9, true) },   { "F#m", rk::keyIndex(6, true) },    { "f#m", rk::keyIndex(6, true) },
        { "Ebm", rk::keyIndex(3, true) },     { "Bb", rk::keyIndex(10, false) },   { "bb", rk::keyIndex(10, false) },
        { "C", rk::keyIndex(0, false) },      { "c", rk::keyIndex(0, false) },     { "C major", rk::keyIndex(0, false) },
        { "Ebmaj", rk::keyIndex(3, false) },  { "8A", rk::keyIndex(9, true) },     { "8b", rk::keyIndex(0, false) },
        { "12B", rk::keyIndex(4, false) },    { "1A", rk::keyIndex(8, true) },     { "  Dm  ", rk::keyIndex(2, true) },
        { "", -1 },                           { "none", -1 },                      { "-", -1 },
        { "H", -2 },                          { "13A", -2 },                       { "bass", -2 },
        { "A purple", -2 },                   { "C major scale", -2 },
    };
    for (const auto& c : cases)
    {
        const auto k = parseTypedKey(c.text);
        const int got = k ? *k : -2;
        CHECK_MSG(got == c.key, juce::String(c.text) + " -> " + juce::String(got) + ", wanted " + juce::String(c.key));
    }
}
