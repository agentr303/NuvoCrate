#include "LinkServer.h"

namespace nuvocrate
{
class LinkServer::Server : public juce::InterprocessConnectionServer
{
public:
    explicit Server(LinkServer& o) : owner(o) {}
    ~Server() override { stop(); }

private:
    juce::InterprocessConnection* createConnectionObject() override
    {
        auto c = std::make_unique<LinkConnection>(owner);
        auto* raw = c.get();
        std::scoped_lock lock(owner.instancesMutex);
        owner.connections.push_back(std::move(c));
        return raw;
    }
    LinkServer& owner;
};

LinkServer::LinkServer(PlaybackEngine& e) : engine(e)
{
    for (auto& s : scratch)
        s.assign(1024, 0.0f);
}

LinkServer::~LinkServer() { stop(); }

bool LinkServer::start(int port)
{
    server = std::make_unique<Server>(*this);
    listening = server->beginWaitingForSocket(port, "127.0.0.1");
    running = true;
    renderThread = std::thread([this] { renderLoop(); });
    return listening;
}

void LinkServer::stop()
{
    running = false;
    if (renderThread.joinable())
        renderThread.join();
    if (server != nullptr)
        server->stop();
    server.reset();
    std::vector<std::unique_ptr<LinkConnection>> dead;
    {
        std::scoped_lock lock(instancesMutex);
        for (auto& inst : live)
            if (inst->ring.isOpen())
                inst->ring.setAttached(false);
        live.clear();
        dead.swap(connections);
    }
    dead.clear();
    listening = false;
}

// ---- Messages (message thread) ---------------------------------------------------------------------------------------
void LinkServer::handleMessage(LinkConnection* from, const juce::var& m)
{
    if (! m.isObject())
        return;
    const auto type = m.getProperty("type", {}).toString();
    std::shared_ptr<Instance> inst;
    {
        std::scoped_lock lock(instancesMutex);
        for (auto& i : live)
            if (i->connection == from)
                inst = i;
    }

    if (type == "hello")
    {
        if (static_cast<int>(m.getProperty("proto", 0)) != link::protocolVersion)
            return;
        const auto ringPath = m.getProperty("ring", {}).toString();
        const auto epoch = static_cast<juce::int64>(m.getProperty("epoch", 0));
        if (inst == nullptr || inst->epoch != epoch)
        {
            auto fresh = std::make_shared<Instance>();
            fresh->connection = from;
            fresh->id = m.getProperty("instance", {}).toString();
            fresh->epoch = epoch;
            if (! fresh->ring.open(juce::File(ringPath)))
                return;
            fresh->ring.setAttached(true);
            fresh->cursor = 0;
            std::scoped_lock lock(instancesMutex);
            if (inst != nullptr)
            {
                fresh->session = inst->session.load();
                live.erase(std::remove(live.begin(), live.end(), inst), live.end());
            }
            live.push_back(fresh);
            inst = fresh;
        }
        inst->host = m.getProperty("host", {}).toString();
        inst->track = m.getProperty("track", {}).toString();
        inst->requestedRole = m.getProperty("role", link::roles::automatic).toString();
        inst->output = link::outputs::index(m.getProperty("output", "mix").toString());
        inst->aux = static_cast<bool>(m.getProperty("aux", false));
        inst->keySource = m.getProperty("keySource", {}).toString();
        inst->key = link::SessionKey::fromVar(m.getProperty("key", {}));

        auto welcome = link::makeMessage("welcome");
        welcome.getDynamicObject()->setProperty("proto", link::protocolVersion);
        welcome.getDynamicObject()->setProperty("app", juce::String(NC_PRODUCT_NAME) + " " + NC_VERSION_STRING);
        if (from != nullptr)
            from->send(welcome);
        chooseSession(inst->requestedRole == link::roles::session ? inst.get() : nullptr);
    }
    else if (inst == nullptr)
        return;
    else if (type == "state")
    {
        if (m.hasProperty("track"))
            inst->track = m.getProperty("track", {}).toString();
        if (m.hasProperty("output"))
            inst->output = link::outputs::index(m.getProperty("output", "mix").toString());
        if (m.hasProperty("aux"))
            inst->aux = static_cast<bool>(m.getProperty("aux", false));
        if (m.hasProperty("keySource"))
            inst->keySource = m.getProperty("keySource", {}).toString();
        if (m.hasProperty("role"))
        {
            inst->requestedRole = m.getProperty("role", {}).toString();
            chooseSession(inst->requestedRole == link::roles::session ? inst.get() : nullptr);
        }
    }
    else if (type == "key")
    {
        inst->key = link::SessionKey::fromVar(m);
        if (inst->session && onSessionKey)
            onSessionKey(inst->key);
    }
    if (inst != nullptr && inst->session)
        publishTransport(*inst);
    if (onInstancesChanged)
        onInstancesChanged();
}

void LinkServer::connectionLost(LinkConnection* from)
{
    // Called on the message thread; the connection object itself is deleted later (not from inside its callback).
    std::shared_ptr<Instance> gone;
    {
        std::scoped_lock lock(instancesMutex);
        for (auto& i : live)
            if (i->connection == from)
                gone = i;
        if (gone != nullptr)
            live.erase(std::remove(live.begin(), live.end(), gone), live.end());
    }
    if (gone != nullptr && gone->ring.isOpen())
        gone->ring.setAttached(false);
    juce::MessageManager::callAsync([this, from] {
        std::scoped_lock lock(instancesMutex);
        connections.erase(std::remove_if(connections.begin(), connections.end(), [from](auto& c) { return c.get() == from; }),
                          connections.end());
    });
    chooseSession(nullptr);
    if (onInstancesChanged)
        onInstancesChanged();
}

void LinkServer::chooseSession(Instance* wanted)
{
    std::vector<std::shared_ptr<Instance>> all;
    {
        std::scoped_lock lock(instancesMutex);
        all = live;
    }
    Instance* current = nullptr;
    for (auto& i : all)
        if (i->session)
            current = i.get();
    Instance* next = wanted != nullptr ? wanted : current;
    if (next == nullptr) // nobody: the first that didn't ask to be output-only
        for (auto& i : all)
            if (i->requestedRole != link::roles::output)
            {
                next = i.get();
                break;
            }
    for (auto& i : all)
    {
        const bool should = i.get() == next;
        if (i->session != should || i.get() == wanted)
        {
            i->session = should;
            sendRole(*i);
        }
    }
    if (next != nullptr)
    {
        publishTransport(*next);
        if (onSessionKey)
            onSessionKey(next->key);
    }
    else
    {
        const juce::SpinLock::ScopedLockType sl(transportLock);
        transport.linked = false;
    }
}

void LinkServer::sendRole(Instance& inst)
{
    if (inst.connection == nullptr)
        return;
    auto msg = link::makeMessage("role");
    msg.getDynamicObject()->setProperty("role", inst.session ? link::roles::session : link::roles::output);
    inst.connection->send(msg);
}

void LinkServer::setNowPlaying(const std::array<juce::String, 5>& names)
{
    if (names == nowPlaying)
        return;
    nowPlaying = names;
    std::scoped_lock lock(instancesMutex);
    for (auto& i : live)
    {
        if (i->connection == nullptr)
            continue;
        auto msg = link::makeMessage("playing");
        const int out = i->output.load();
        msg.getDynamicObject()->setProperty("name", names[static_cast<std::size_t>(out)]);
        msg.getDynamicObject()->setProperty("layer", link::outputs::names[out]);
        i->connection->send(msg);
    }
}

std::vector<LinkServer::InstanceInfo> LinkServer::instances() const
{
    std::vector<InstanceInfo> out;
    std::scoped_lock lock(instancesMutex);
    for (auto& i : live)
    {
        InstanceInfo info;
        info.id = i->id;
        info.host = i->host;
        info.track = i->track;
        info.role = i->requestedRole;
        info.session = i->session;
        info.output = link::outputs::names[i->output.load()];
        info.aux = i->aux;
        info.key = i->key;
        info.keySource = i->keySource;
        if (i->ring.isOpen())
        {
            info.sampleRate = i->ring.sampleRate();
            info.latency = i->ring.latency();
            info.underruns = i->ring.underruns();
        }
        out.push_back(info);
    }
    return out;
}

LinkServer::Transport LinkServer::sessionTransport() const
{
    const juce::SpinLock::ScopedLockType sl(transportLock);
    return transport;
}

void LinkServer::publishTransport(const Instance& inst)
{
    const juce::SpinLock::ScopedLockType sl(transportLock);
    transport.linked = true;
    transport.host = inst.host;
    transport.track = inst.track;
    transport.key = inst.key;
    if (inst.ring.isOpen())
    {
        transport.sampleRate = inst.ring.sampleRate();
        transport.underruns = inst.ring.underruns();
    }
}

// ---- Rendering -------------------------------------------------------------------------------------------------------
void LinkServer::renderLoop()
{
    juce::Thread::setCurrentThreadName("NuvoCrate link render");
    while (running)
    {
        renderPass();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void LinkServer::renderPass()
{
    std::vector<std::shared_ptr<Instance>> all;
    {
        std::scoped_lock lock(instancesMutex);
        all = live;
    }
    // The session first: it resolves starts and follows the DAW's transport for every output.
    std::stable_sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a->session > b->session; });
    for (auto& inst : all)
        if (inst->ring.isOpen())
            renderInstance(*inst);
}

void LinkServer::renderInstance(Instance& inst)
{
    link::Snapshot snaps[link::snapshotSlots];
    const int got = inst.ring.readSnapshots(inst.cursor, snaps, link::snapshotSlots);
    for (int i = 0; i < got; ++i)
        inst.history.push_back(snaps[i]);
    while (inst.history.size() > 1024)
        inst.history.pop_front();
    inst.ring.beat();
    if (inst.history.empty())
        return;
    if (inst.session && got > 0)
    {
        // Render thread: only what the snapshots carry (the strings and key belong to the message thread).
        const auto& s = inst.history.back();
        const juce::SpinLock::ScopedLockType sl(transportLock);
        transport.playing = s.isPlaying();
        transport.bpm = s.bpm;
        transport.ppq = s.ppq;
        transport.barStartPpq = s.barStartPpq;
        transport.numerator = s.numerator;
        transport.denominator = s.denominator;
        transport.nonRealtime = (s.flags & link::nonRealtime) != 0;
        transport.underruns = inst.ring.underruns();
    }

    const double rate = inst.ring.sampleRate();
    const int latency = inst.ring.latency();
    // The plugin's SYNC correction: frame f carries host position f - latency - sync (+ plays later). Below 0 it
    // renders positions the host hasn't reached yet: carried on from its newest snapshot at its tempo (a jump or a start
    // is then heard up to |sync| late), at most a whole latency ahead.
    const std::int64_t sync = std::clamp<std::int64_t>(inst.ring.syncOffset(), -latency, static_cast<std::int64_t>(rate));
    const auto& latest = inst.history.back();
    const std::int64_t target = latest.frame + latest.numSamples + latency;
    std::int64_t write = inst.ring.writePos();
    const std::int64_t read = inst.ring.readPos();
    if (write < read) // attaching late, or the app stalled: what the plugin already played is gone
    {
        write = read;
        inst.ring.seekWrite(write);
    }
    const std::int64_t limit = read + inst.ring.capacity() - 4096;
    const std::int64_t end = std::min(target, limit);
    const bool isSession = inst.session.load();

    while (write < end)
    {
        const int n = static_cast<int>(std::min<std::int64_t>(end - write, 512));
        std::array<float*, link::numChannels> ptrs {};
        for (int c = 0; c < link::numChannels; ++c)
        {
            std::fill(scratch[static_cast<std::size_t>(c)].begin(), scratch[static_cast<std::size_t>(c)].begin() + n, 0.0f);
            ptrs[static_cast<std::size_t>(c)] = scratch[static_cast<std::size_t>(c)].data();
        }
        // Frames write..write+n carry host frames g = f - latency; split where the snapshot changes.
        int done = 0;
        while (done < n)
        {
            const std::int64_t g = write + done - latency - sync;
            // The snapshot covering host frame g (the newest that starts at or before it).
            const link::Snapshot* s = nullptr;
            const link::Snapshot* next = nullptr;
            for (auto it = inst.history.rbegin(); it != inst.history.rend(); ++it)
            {
                if (it->frame <= g)
                {
                    s = &*it;
                    break;
                }
                next = &*it;
            }
            int run = n - done;
            if (s == nullptr) // before anything the plugin has told us: silence up to its first snapshot
            {
                if (next != nullptr)
                    run = static_cast<int>(std::min<std::int64_t>(run, next->frame - g));
                done += run;
                continue;
            }
            if (next != nullptr)
                run = static_cast<int>(std::min<std::int64_t>(run, next->frame - g));
            run = std::max(1, run);

            ClockSegment seg;
            seg.hostPlaying = s->isPlaying();
            seg.bpm = s->bpm > 0.0 ? s->bpm : 120.0;
            seg.numerator = std::max(1, s->numerator);
            seg.outputRate = rate;
            seg.beatsPerFrame = seg.bpm / 60.0 / rate;
            const double framesIn = static_cast<double>(g - s->frame);
            if (seg.hostPlaying)
            {
                seg.beat = s->ppq + framesIn * seg.beatsPerFrame;
                inst.freeClock.reset();
            }
            else
            {
                seg.beat = inst.freeClock.beatAt(g, rate, seg.bpm, engine.freeBeatAt(s->wallMs + framesIn * 1000.0 / rate, seg.bpm));
                inst.freeClock.advance(g, run);
            }

            std::array<float*, link::numChannels> at {};
            for (int c = 0; c < link::numChannels; ++c)
                at[static_cast<std::size_t>(c)] = ptrs[static_cast<std::size_t>(c)] + done;
            engine.render(seg, at.data(), run, isSession, false);
            done += run;
        }
        // What this instance plays on its main output is chosen by the plugin; aux layers go to their own pairs.
        inst.ring.write(ptrs.data(), n);
        write += n;
    }
}
} // namespace nuvocrate
