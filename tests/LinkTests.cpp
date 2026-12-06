// NuvoCrate Link without a DAW: the plugin's side of the ring is played here, block by block, against the app's
// LinkServer. The rule under test (LinkRing.h): ring frame f carries the music at host frame f - latency.

#include "TestSupport.h"

#include <juce_events/juce_events.h>

#include <nuvo/analysis/rk/KeyTypes.h>

#include "core/LinkServer.h"
#include "core/PlaybackEngine.h"

using namespace nuvocrate;

namespace
{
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

struct FakePlugin
{
    juce::TemporaryFile ringFile { ".ncring" };
    link::LinkRing ring;
    double rate = 48000.0;
    int latency = 2048, block = 480;
    std::int64_t frame = 0;
    double wallJitterMs = 0.0;     // a real audio callback is never exactly on time
    juce::Random jitter { 7 };
    std::vector<float> outL, outR; // what the plugin's main output played, frame by frame
    int underruns = 0;

    juce::var hello(const juce::String& role = "auto") const
    {
        auto m = link::makeMessage("hello");
        auto* o = m.getDynamicObject();
        o->setProperty("proto", link::protocolVersion);
        o->setProperty("instance", "test-1");
        o->setProperty("ring", ringFile.getFile().getFullPathName());
        o->setProperty("epoch", 1);
        o->setProperty("host", "Test DAW");
        o->setProperty("track", "Master");
        o->setProperty("role", role);
        o->setProperty("output", "mix");
        o->setProperty("keySource", "manual");
        link::SessionKey k;
        k.tonic = 9;
        k.minor = true;
        k.name = "A minor";
        k.camelot = "8A";
        k.source = "manual";
        o->setProperty("key", k.toVar());
        return m;
    }

    // One host block: publish the transport, let the app render, read our block back.
    void process(LinkServer& server, bool playing, double ppq, double bpm)
    {
        link::Snapshot s;
        s.frame = frame;
        s.numSamples = block;
        s.flags = (playing ? link::playing : 0) | link::hasPpq;
        s.ppq = ppq;
        s.bpm = bpm;
        s.wallMs = frame * 1000.0 / rate + (jitter.nextDouble() * 2.0 - 1.0) * wallJitterMs;
        ring.publishSnapshot(s);
        server.renderPass();
        std::vector<float> l(static_cast<std::size_t>(block)), r(static_cast<std::size_t>(block));
        if (! ring.read(frame, block, 0, l.data(), r.data()))
        {
            ++underruns;
            std::fill(l.begin(), l.end(), 0.0f);
        }
        ring.markRead(frame + block);
        outL.insert(outL.end(), l.begin(), l.end());
        frame += block;
    }
};

std::vector<int> onsets(const std::vector<float>& x, int minGap)
{
    std::vector<int> out;
    for (int i = 0; i < static_cast<int>(x.size()); ++i)
        if (std::abs(x[static_cast<std::size_t>(i)]) > 0.3f && (out.empty() || i - out.back() > minGap))
            out.push_back(i);
    return out;
}
} // namespace

TEST("link: the app's audio lands on the host's beats after delay compensation")
{
    PlaybackEngine engine;
    LinkServer server(engine);
    FakePlugin plugin;
    CHECK(plugin.ring.create(plugin.ringFile.getFile(), plugin.rate, plugin.latency, plugin.block, 1));
    server.handleMessage(nullptr, plugin.hello());
    CHECK(server.instances().size() == 1);
    CHECK(server.instances()[0].session);
    const auto t = server.sessionTransport();
    CHECK(t.linked && t.key.tonic == 9 && t.key.minor && t.host == "Test DAW");

    PlaybackEngine::Target target;
    target.bpm = 125.0;
    target.rate = plugin.rate;
    engine.setTarget(target);
    engine.setQuantise(Quantise::bar);
    engine.load(0, clicks(125.0, plugin.rate));
    CHECK(engine.waitForRenders(10000));

    // The host plays from beat 0 at 125 BPM for 3 bars.
    const double bpm = 125.0, spb = plugin.rate * 60.0 / bpm;
    const int blocks = static_cast<int>(12 * spb / plugin.block);
    for (int b = 0; b < blocks; ++b)
        plugin.process(server, true, static_cast<double>(plugin.frame) / spb, bpm);
    CHECK(plugin.underruns == 0);

    // After the host's delay compensation (it shifts the plugin's output back by `latency`), beat n is at n * spb.
    const auto on = onsets(plugin.outL, static_cast<int>(spb / 2));
    CHECK_MSG(on.size() >= 8, juce::String(static_cast<int>(on.size())));
    for (std::size_t i = 0; i < on.size(); ++i)
    {
        const double compensated = on[i] - plugin.latency;
        const double nearestBeat = std::round(compensated / spb);
        CHECK_NEAR(compensated, nearestBeat * spb, 2.0);
    }
    if (! on.empty())
        CHECK_NEAR(on[0] - plugin.latency, 0.0, 2.0);
}

TEST("link: a loop jump in the host restarts the pattern on the jump")
{
    PlaybackEngine engine;
    LinkServer server(engine);
    FakePlugin plugin;
    plugin.block = 512;
    plugin.latency = 1024;
    CHECK(plugin.ring.create(plugin.ringFile.getFile(), plugin.rate, plugin.latency, plugin.block, 1));
    server.handleMessage(nullptr, plugin.hello());
    PlaybackEngine::Target target;
    target.bpm = 120.0;
    target.rate = plugin.rate;
    engine.setTarget(target);
    engine.load(0, clicks(120.0, plugin.rate));
    CHECK(engine.waitForRenders(10000));

    const double spb = 24000.0;
    // Play 2.5 beats, then the host loops back to beat 0 (at a block boundary).
    double ppq = 0.0;
    const std::int64_t jumpBlock = 117; // 117 * 512 = 59904 frames = 2.496 beats
    std::int64_t jumpFrame = 0;
    for (int b = 0; b < 300; ++b)
    {
        if (b == jumpBlock)
        {
            ppq = 0.0;
            jumpFrame = plugin.frame;
        }
        plugin.process(server, true, ppq, 120.0);
        ppq += plugin.block / spb;
    }
    CHECK(plugin.underruns == 0);
    // A click at the host frame of the jump (it is beat 0 again), shifted by the latency.
    bool found = false;
    for (int i = -8; i < 64; ++i)
    {
        const auto idx = static_cast<std::size_t>(jumpFrame + plugin.latency + i);
        found = found || (idx < plugin.outL.size() && std::abs(plugin.outL[idx]) > 0.3f);
    }
    CHECK(found);
}

TEST("link: stopped host - the free clock still plays, and SESSION follows the instances")
{
    PlaybackEngine engine;
    LinkServer server(engine);
    FakePlugin a, b;
    CHECK(a.ring.create(a.ringFile.getFile(), a.rate, a.latency, a.block, 1));
    CHECK(b.ring.create(b.ringFile.getFile(), b.rate, b.latency, b.block, 1));
    server.handleMessage(nullptr, a.hello());
    CHECK(server.instances().size() == 1 && server.instances()[0].session);

    PlaybackEngine::Target target;
    target.bpm = 120.0;
    target.rate = a.rate;
    engine.setTarget(target);
    engine.load(0, clicks(120.0, a.rate));
    CHECK(engine.waitForRenders(10000));
    for (int i = 0; i < 200; ++i)
        a.process(server, false, 0.0, 120.0);
    CHECK(a.underruns == 0);
    const auto on = onsets(a.outL, 12000);
    CHECK_MSG(on.size() >= 3, juce::String(static_cast<int>(on.size())));
    if (on.size() >= 3)
        CHECK_NEAR(on[2] - on[1], 24000.0, 2.0);
    CHECK(! server.sessionTransport().playing);
}

TEST("link: a real socket - hello, welcome and role")
{
    PlaybackEngine engine;
    LinkServer server(engine);
    const int port = 52990;
    CHECK(server.start(port));

    FakePlugin plugin;
    CHECK(plugin.ring.create(plugin.ringFile.getFile(), plugin.rate, plugin.latency, plugin.block, 1));

    struct Client : juce::InterprocessConnection
    {
        Client() : juce::InterprocessConnection(true, link::connectionMagic) {}
        ~Client() override { disconnect(); }
        void connectionMade() override {}
        void connectionLost() override {}
        void messageReceived(const juce::MemoryBlock& d) override { got.add(link::decode(d).getProperty("type", {}).toString()); }
        juce::StringArray got;
    } client;
    CHECK(client.connectToSocket("127.0.0.1", port, 2000));
    client.sendMessage(link::encode(plugin.hello()));
    for (int i = 0; i < 100 && ! (client.got.contains("welcome") && client.got.contains("role")); ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    CHECK_MSG(client.got.contains("welcome") && client.got.contains("role"), client.got.joinIntoString(","));
    CHECK(server.instances().size() == 1);
    client.disconnect();
    for (int i = 0; i < 50 && ! server.instances().empty(); ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    CHECK(server.instances().empty());
    server.stop();
}

TEST("link: stopped host - the app's own clock counts samples, so jittery callbacks don't crackle")
{
    PlaybackEngine engine;
    LinkServer server(engine);
    FakePlugin a;
    a.wallJitterMs = 1.5;
    CHECK(a.ring.create(a.ringFile.getFile(), a.rate, a.latency, a.block, 1));
    server.handleMessage(nullptr, a.hello());
    PlaybackEngine::Target target;
    target.bpm = 120.0;
    target.rate = a.rate;
    engine.setTarget(target);
    engine.setQuantise(Quantise::off);
    // A 1 kHz sine loop, 4 beats at 120 BPM, seamless.
    auto s = std::make_shared<SourceAudio>();
    s->audio.setSize(2, 96000);
    for (int i = 0; i < 96000; ++i)
        for (int ch = 0; ch < 2; ++ch)
            s->audio.setSample(ch, i, 0.5f * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * 1000.0 * i / 48000.0)));
    s->rate = 48000.0;
    s->bpm = 120.0;
    s->beats = 4.0;
    s->type = 2;
    s->kind = 2;
    engine.load(0, s, true);
    CHECK(engine.waitForRenders(10000));
    for (int i = 0; i < 300; ++i)
        a.process(server, false, 0.0, 120.0);
    // From well after the start: the largest step between neighbouring samples is a sine's, not a jump.
    const auto& x = a.outL;
    const float sineStep = static_cast<float>(0.5 * 2.0 * juce::MathConstants<double>::pi * 1000.0 / 48000.0);
    float worst = 0.0f;
    for (std::size_t i = 20000; i + 1 < x.size(); ++i)
        worst = std::max(worst, std::abs(x[i + 1] - x[i]));
    std::cout << "  largest sample step " << worst << " (a clean 1 kHz sine: " << sineStep << ")\n";
    CHECK_MSG(worst < sineStep * 1.05f, juce::String(worst));
}
