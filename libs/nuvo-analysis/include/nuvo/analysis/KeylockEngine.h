#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "signalsmith-stretch.h"

namespace nevo::audio
{

enum class KeylockQuality
{
    DJPerformance,  // ~40ms window, low latency (~10-15ms delay), responsive jog/scratch
    StudioHiFi      // ~120ms window, 4x Kaiser overlap, pristine polyphonic chords & sub-bass resolution
};

// KeylockEngine
//
// Clean, high-performance time-stretch and pitch-shift engine powered by
// Signalsmith Stretch (MIT License, header-only).
//
// Real-time safe: no dynamic allocation in processBlock, zero external DLL
// dependencies, and smooth transient preservation.
class KeylockEngine
{
public:
    KeylockEngine() = default;
    ~KeylockEngine() { release(); }

    KeylockEngine(const KeylockEngine&) = delete;
    KeylockEngine& operator=(const KeylockEngine&) = delete;

    void prepare(double sampleRate, KeylockQuality quality = KeylockQuality::StudioHiFi)
    {
        currentSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
        currentChannels = 2;
        currentQuality = quality;

        // Configure based on quality mode:
        // StudioHiFi: ~64ms window with 4x Kaiser overlap (pristine bass resolution & polyphonic chords)
        // DJPerformance: ~32ms window with 4x Kaiser overlap (ultra-low latency for performance mixing)
        const double windowSec = (quality == KeylockQuality::StudioHiFi) ? 0.12 : 0.032;
        const double intervalSec = windowSec * 0.25;

        const int blockSamples = static_cast<int>(currentSampleRate * windowSec);
        const int intervalSamples = static_cast<int>(currentSampleRate * intervalSec);
        stretch.configure(currentChannels, blockSamples, intervalSamples, false);
        stretch.reset();

        pitchScale.store(1.0, std::memory_order_release);
        active.store(true, std::memory_order_release);
    }

    void setQuality(KeylockQuality quality)
    {
        if (currentQuality == quality)
            return;
        prepare(currentSampleRate, quality);
    }

    [[nodiscard]] KeylockQuality getQuality() const
    {
        return currentQuality;
    }

    void release()
    {
        const bool wasActive = active.exchange(false, std::memory_order_acq_rel);
        if (wasActive)
            stretch.reset();
        pitchScale.store(1.0, std::memory_order_release);
    }

    void reset()
    {
        if (active.load(std::memory_order_acquire))
            stretch.reset();
    }

    void resetWithAudio(const float* const* audio, int numChannels, int numSamples)
    {
        if (! active.load(std::memory_order_acquire))
            return;

        stretch.reset();
        if (audio != nullptr && numSamples > 0 && numChannels > 0)
        {
            const int count = std::min(numSamples, stretch.seekLength());
            stretch.seek(audio, count, 1.0);
        }
    }

    // Latency and seeking (Signalsmith Stretch). Audio-thread safe once the internal buffers have
    // been warmed up by one call of each after prepare() (DeckDevice does this in prepareToPlay).
    // Output lags input by getInputLatency() + rate * getOutputLatency() input samples, which is
    // getOutputSeekLength(rate).
    [[nodiscard]] int getInputLatency() const { return stretch.inputLatency(); }
    [[nodiscard]] int getOutputLatency() const { return stretch.outputLatency(); }
    [[nodiscard]] int getSeekLength() const { return stretch.seekLength(); }
    [[nodiscard]] int getOutputSeekLength(double rate) const
    {
        return stretch.outputSeekLength(static_cast<float>(rate));
    }

    // Jump the input to a new place without interrupting the output: `inputs` is the pre-roll
    // ending at the new input position.
    template<class Inputs>
    void seek(Inputs&& inputs, int inputSamples, double rate)
    {
        stretch.seek(inputs, inputSamples, rate);
    }

    // Restart so the next process() output begins exactly at inputs[0]; needs
    // getOutputSeekLength(rate) samples of input.
    template<class Inputs>
    void outputSeek(Inputs&& inputs, int inputLength)
    {
        stretch.outputSeek(inputs, inputLength);
    }

    void setPitchScale(double scale)
    {
        const double clamped = juce::jlimit(0.25, 4.0, scale);
        pitchScale.store(clamped, std::memory_order_release);
        if (active.load(std::memory_order_acquire))
        {
            // Tonality limit preserves natural high-frequency transient texture (hi-hats, cymbals, clicks)
            const float tonalityLimit = static_cast<float>(8000.0 / currentSampleRate);
            stretch.setTransposeFactor(static_cast<float>(clamped), tonalityLimit);
        }
    }

    [[nodiscard]] double getPitchScale() const
    {
        return pitchScale.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool isActive() const
    {
        return active.load(std::memory_order_acquire);
    }

    [[nodiscard]] int getLatencySamples() const
    {
        return stretch.outputLatency();
    }

    [[nodiscard]] unsigned int getBlockSize() const
    {
        return static_cast<unsigned int>(stretch.blockSamples());
    }

    static constexpr double passthroughEpsilon = 1.0e-3;

    // Process variable inputSamples -> outputSamples
    template<class Inputs, class Outputs>
    void process(Inputs&& inputs, int inputSamples, Outputs&& outputs, int outputSamples)
    {
        if (! active.load(std::memory_order_acquire))
        {
            const int count = std::min(inputSamples, outputSamples);
            for (int c = 0; c < currentChannels; ++c)
            {
                std::copy(inputs[c], inputs[c] + count, outputs[c]);
                if (outputSamples > count)
                    std::fill(outputs[c] + count, outputs[c] + outputSamples, 0.0f);
            }
            return;
        }

        const double pitch = pitchScale.load(std::memory_order_acquire);

        const float tonalityLimit = static_cast<float>(8000.0 / currentSampleRate);
        stretch.setTransposeFactor(static_cast<float>(pitch), tonalityLimit);
        stretch.process(inputs, inputSamples, outputs, outputSamples);
    }

    // Convenience 1:1 stereo process
    void process(const float* inL, const float* inR,
                 float* outL, float* outR,
                 int numSamples)
    {
        const float* inPtrs[2] = { inL, inR };
        float* outPtrs[2] = { outL, outR };
        process(inPtrs, numSamples, outPtrs, numSamples);
    }

private:
    signalsmith::stretch::SignalsmithStretch<float> stretch;
    std::atomic<bool> active { false };
    std::atomic<double> pitchScale { 1.0 };
    double currentSampleRate = 48000.0;
    int currentChannels = 2;
    KeylockQuality currentQuality = KeylockQuality::StudioHiFi;
};

} // namespace nevo::audio
