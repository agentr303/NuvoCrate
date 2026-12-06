#pragma once

// NuvoCrate Link (NUVOCRATE_PLAN.md section 6).
//
// Each block it files the host's transport in its ring (LinkRing.h) and plays what the app wrote for these frames: the
// mix or one layer on the main output, layers A-D on the aux outputs. It reports `latency` samples of latency, so the
// app's audio - rendered for host position f - latency - lands on the beat after the host's delay compensation; the
// track's own audio passes through delayed by the same amount, so it stays where it was.

#include <juce_audio_processors/juce_audio_processors.h>

#include <nuvocrate/LinkProtocol.h>
#include <nuvocrate/LinkRing.h>

#include "LinkClient.h"
#include "ListenKey.h"

namespace nuvocrate
{
class LinkProcessor : public juce::AudioProcessor, private juce::Timer
{
public:
    LinkProcessor();
    ~LinkProcessor() override;

    void prepareToPlay(double sampleRate, int maximumBlockSize) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "NuvoCrate Link"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& dest) override;
    void setStateInformation(const void* data, int size) override;
    void updateTrackProperties(const TrackProperties& properties) override;

    // ---- The editor's side (message thread) ----
    struct Settings
    {
        juce::String role = link::roles::automatic;
        int output = 0;                       // 0 mix, 1..4 layers A..D
        bool aux = false;                     // layers also on their own aux pairs
        juce::String keySource = link::keySources::listen;
        int manualKey = -1;                   // rk index
        bool locked = false;
        bool passInput = true;
    };
    [[nodiscard]] Settings settings() const;
    void setSettings(const Settings& s);

    struct Status
    {
        bool appRunning = false, attached = false, session = false;
        bool playing = false;
        double bpm = 0.0, ppq = 0.0;
        int numerator = 4;
        link::SessionKey key;                 // what this instance tells the app
        float listenProgress = 0.0f;
        juce::String nowPlaying, trackName;
        int latency = 0;
        juce::int64 underruns = 0;
        bool nonRealtime = false;
        float levelL = 0.0f, levelR = 0.0f;
    };
    [[nodiscard]] Status status() const;
    void resetListening() { listen.reset(); }
    static bool openApp();

private:
    static BusesProperties buses();
    void timerCallback() override;      // the key: picks the source's key and sends it when it changes
    juce::var helloMessage();
    void sendState();
    void makeRing(double sampleRate, int maxBlock);

    LinkClient client { [this] { return helloMessage(); } };
    ListenKey listen;
    link::LinkRing ring;
    juce::File ringFile;
    const juce::String instanceId = juce::Uuid().toString();
    std::atomic<std::int64_t> epoch { 0 };
    std::int64_t frame = 0;
    int latency = 2048;
    juce::AudioBuffer<float> delay;     // the input, delayed by `latency`
    int delayPos = 0;
    std::vector<float> scratchL, scratchR;
    std::atomic<bool> wroteOnce { false };

    mutable juce::SpinLock settingsLock;
    Settings current;
    std::atomic<int> outputIndex { 0 };
    std::atomic<bool> auxOn { false }, passInput { true }, listenOn { true };

    mutable juce::SpinLock keyLock;     // trackName and sentKey (message thread, client thread)
    juce::String trackName;
    link::SessionKey sentKey;
    juce::String sentTrackName;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);

    std::atomic<bool> lastPlaying { false }, lastNonRealtime { false };
    std::atomic<double> lastBpm { 0.0 }, lastPpq { 0.0 };
    std::atomic<int> lastNumerator { 4 };
    std::atomic<float> levelL { 0.0f }, levelR { 0.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LinkProcessor)
};
} // namespace nuvocrate
