#pragma once

// The plugin's control channel to the app (LinkProtocol.h): connects to 127.0.0.1, says hello, and tries again every
// second while the app isn't running. Callbacks come on the connection's own thread; nothing here touches audio.

#include <juce_events/juce_events.h>

#include <nuvocrate/LinkProtocol.h>

namespace nuvocrate
{
class LinkClient : private juce::InterprocessConnection, private juce::Thread
{
public:
    // `hello` builds the hello message (it may be called on the client's thread).
    explicit LinkClient(std::function<juce::var()> hello);
    ~LinkClient() override;

    void send(const juce::var& message);
    void sendHelloAgain() { helloPending = true; notify(); }

    [[nodiscard]] bool connected() const { return isConnected() && welcomed.load(); }
    [[nodiscard]] juce::String assignedRole() const;
    [[nodiscard]] juce::String nowPlaying() const;
    [[nodiscard]] juce::String appName() const;

private:
    void run() override;
    void connectionMade() override;
    void connectionLost() override;
    void messageReceived(const juce::MemoryBlock& data) override;

    std::function<juce::var()> makeHello;
    std::atomic<bool> welcomed { false }, helloPending { false };
    mutable juce::SpinLock lock;
    juce::String role, playing, app;
};
} // namespace nuvocrate
