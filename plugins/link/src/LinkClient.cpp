#include "LinkClient.h"

namespace nuvocrate
{
LinkClient::LinkClient(std::function<juce::var()> hello)
    : juce::InterprocessConnection(false, link::connectionMagic), juce::Thread("NuvoCrate Link client"), makeHello(std::move(hello))
{
    startThread(juce::Thread::Priority::low);
}

LinkClient::~LinkClient()
{
    signalThreadShouldExit();
    notify();
    stopThread(3000);
    disconnect();
}

void LinkClient::run()
{
    while (! threadShouldExit())
    {
        if (! isConnected())
        {
            welcomed = false;
            if (connectToSocket("127.0.0.1", link::defaultPort, 300))
                helloPending = true;
        }
        if (isConnected() && helloPending.exchange(false))
            send(makeHello());
        wait(1000);
    }
}

void LinkClient::send(const juce::var& message)
{
    if (isConnected())
        sendMessage(link::encode(message));
}

void LinkClient::connectionMade() { helloPending = true; notify(); }

void LinkClient::connectionLost()
{
    welcomed = false;
    const juce::SpinLock::ScopedLockType sl(lock);
    role.clear();
    playing.clear();
}

void LinkClient::messageReceived(const juce::MemoryBlock& data)
{
    const auto m = link::decode(data);
    const auto type = m.getProperty("type", {}).toString();
    const juce::SpinLock::ScopedLockType sl(lock);
    if (type == "welcome")
    {
        welcomed = true;
        app = m.getProperty("app", {}).toString();
    }
    else if (type == "role")
        role = m.getProperty("role", {}).toString();
    else if (type == "playing")
        playing = m.getProperty("name", {}).toString();
}

juce::String LinkClient::assignedRole() const
{
    const juce::SpinLock::ScopedLockType sl(lock);
    return role;
}

juce::String LinkClient::nowPlaying() const
{
    const juce::SpinLock::ScopedLockType sl(lock);
    return playing;
}

juce::String LinkClient::appName() const
{
    const juce::SpinLock::ScopedLockType sl(lock);
    return app;
}
} // namespace nuvocrate
