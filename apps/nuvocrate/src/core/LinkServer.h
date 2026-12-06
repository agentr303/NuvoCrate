#pragma once

// The app's side of NuvoCrate Link (NUVOCRATE_PLAN.md section 2).
//
//  - A local socket server (127.0.0.1 only) takes each plugin instance's control connection.
//  - Each instance's ring is opened when it says hello. A render thread reads every ring's transport snapshots and
//    writes audio ahead of the plugin: frame f carries the music at the host position of frame f - latency (see
//    LinkRing.h), so the host's delay compensation lands it on the grid.
//  - One instance is the SESSION (its transport drives starts and stops, its key is the session key); the others are
//    output taps. A plugin asks for a role; the app keeps exactly one session.

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <juce_events/juce_events.h>

#include <nuvocrate/LinkProtocol.h>
#include <nuvocrate/LinkRing.h>

#include "PlaybackEngine.h"

namespace nuvocrate
{
class LinkServer
{
public:
    explicit LinkServer(PlaybackEngine& engine);
    ~LinkServer();

    bool start(int port = link::defaultPort);
    void stop();
    [[nodiscard]] bool isListening() const { return listening; }
    [[nodiscard]] bool wasStarted() const { return running; }

    struct InstanceInfo
    {
        juce::String id, host, track, role, output, keySource;
        bool aux = false, session = false;
        link::SessionKey key;
        double sampleRate = 0.0;
        int latency = 0;
        juce::int64 underruns = 0;
        bool appAudioFlowing = false;
    };
    std::vector<InstanceInfo> instances() const;

    struct Transport
    {
        bool linked = false;     // a session instance is connected
        bool playing = false, nonRealtime = false;
        double bpm = 120.0, ppq = 0.0, barStartPpq = 0.0, sampleRate = 48000.0;
        int numerator = 4, denominator = 4;
        juce::String host, track;
        link::SessionKey key;
        juce::int64 underruns = 0;
    };
    [[nodiscard]] Transport sessionTransport() const;

    // What each output plays now (sent to the instances whose output it is). Message thread.
    void setNowPlaying(const std::array<juce::String, 5>& names);

    // Message thread callbacks.
    std::function<void()> onInstancesChanged;
    std::function<void(const link::SessionKey&)> onSessionKey;

    // ---- Used by the connection objects (message thread) ----
    void handleMessage(class LinkConnection* from, const juce::var& message);
    void connectionLost(class LinkConnection* from);
    // Tests: render one pass now (instead of the thread).
    void renderPass();

private:
    struct Instance
    {
        LinkConnection* connection = nullptr;
        juce::String id, host, track, keySource, requestedRole;
        std::atomic<int> output { 0 };
        std::atomic<bool> aux { false }, session { false };
        link::SessionKey key;
        juce::int64 epoch = -1;
        SampleClock freeClock; // render thread only
        link::LinkRing ring;
        std::int64_t cursor = 0;
        std::deque<link::Snapshot> history;
        juce::int64 lastHeartbeatWrite = 0;
    };
    class Server;

    void renderLoop();
    void renderInstance(Instance& inst);
    void chooseSession(Instance* wanted);
    void sendRole(Instance& inst);
    void publishTransport(const Instance& inst);

    PlaybackEngine& engine;
    std::unique_ptr<Server> server;
    std::atomic<bool> listening { false }, running { false };
    std::thread renderThread;

    mutable std::mutex instancesMutex;
    std::vector<std::shared_ptr<Instance>> live;
    std::vector<std::unique_ptr<LinkConnection>> connections;

    mutable juce::SpinLock transportLock;
    Transport transport;
    std::array<juce::String, 5> nowPlaying;

    // Render scratch (render thread only).
    std::array<std::vector<float>, link::numChannels> scratch;
};

class LinkConnection : public juce::InterprocessConnection
{
public:
    explicit LinkConnection(LinkServer& s) : juce::InterprocessConnection(true, link::connectionMagic), owner(s) {}
    ~LinkConnection() override { disconnect(); }
    void connectionMade() override {}
    void connectionLost() override { owner.connectionLost(this); }
    void messageReceived(const juce::MemoryBlock& data) override { owner.handleMessage(this, link::decode(data)); }
    void send(const juce::var& message) { sendMessage(link::encode(message)); }

private:
    LinkServer& owner;
};
} // namespace nuvocrate
