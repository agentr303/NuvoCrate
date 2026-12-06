#pragma once

// LISTEN (NUVOCRATE_PLAN.md section 2, "Where the session key comes from"): the DAW doesn't send a key, so the plugin
// on the master bus listens for it. The audio thread pushes a mono copy into a FIFO; a background thread runs Mode
// Match's streaming key analyser (rk::KeyAnalyzer) over it and reads the key every couple of seconds.

#include <juce_audio_basics/juce_audio_basics.h>

#include <nuvo/analysis/rk/KeyAnalyzer.h>
#include <nuvocrate/LinkProtocol.h>

namespace nuvocrate
{
class ListenKey : private juce::Thread
{
public:
    ListenKey();
    ~ListenKey() override;

    void prepare(double sampleRate);
    // Audio thread: never blocks, drops what doesn't fit.
    void push(const juce::AudioBuffer<float>& buffer, int numChannels, int numSamples);
    void reset() { resetRequested = true; }

    // The key heard so far (invalid until there is a clear one).
    [[nodiscard]] link::SessionKey key() const;
    // How much music it has heard (0..1, full after ~30 s): the editor's ring before a key is out.
    [[nodiscard]] float progress() const { return heard.load(); }

    static double confidenceOf(const rk::KeySummary& s);

private:
    void run() override;
    juce::AbstractFifo fifo { 1 << 17 };
    std::vector<float> data = std::vector<float>(1 << 17);
    std::atomic<double> rate { 0.0 };
    std::atomic<bool> resetRequested { false };
    std::atomic<float> heard { 0.0f };
    mutable juce::SpinLock lock;
    link::SessionKey current;
};
} // namespace nuvocrate
