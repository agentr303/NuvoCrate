#pragma once

// Renders a sample for playback in the session's tempo and key (NUVOCRATE_PLAN.md section 2, "Timing", and section 5,
// "Preview"): the whole loop is rendered once, offline, at the target tempo, pitch and sample rate, and the players
// then only index into it by beat position. That keeps playback sample-accurate and phase-locked to the host with no
// stretch latency on the audio thread, and lets a tempo change re-render in the background.
//
// Loops: time-stretched and pitched with Signalsmith Stretch (MIT) through its offline `exact` call, at the file's own
// sample rate, and only when the tempo or key actually changes (the stretch is never transparent). The loop is padded
// circularly (its end before its start and its start after its end), so the stretch sees a seamless cycle and the
// rendered loop has no click at the wrap. One-shots: resampled (pitch follows speed, as a sampler plays them).
// The change of sample rate, to the DAW's or the audio device's, is a separate band-limited resample (windowed sinc),
// circular for loops.
//
// Allocates and takes time (a 4-bar loop: a few to a few tens of milliseconds): call it on a worker thread.

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "signalsmith-stretch.h"

namespace nuvo::analysis
{
struct PlaybackRequest
{
    double sourceRate = 44100.0;
    double sourceBpm = 0.0;        // 0: a one-shot
    double sourceBeats = 0.0;      // the loop's length in beats
    double beatOneSeconds = 0.0;   // where the loop's first beat is in the file
    double targetRate = 48000.0;
    double targetBpm = 120.0;
    double semitones = 0.0;        // transpose (key match plus the user's shift)
    bool reverse = false;
    bool stretchDrums = true;      // false: a loop is resampled (pitch follows tempo), for drums that should stay crisp
};

struct Rendered
{
    juce::AudioBuffer<float> audio; // always 2 channels
    double rate = 48000.0;
    double bpm = 0.0;               // 0 for a one-shot
    double beats = 0.0;             // length in beats at `bpm` (loops)
    double semitones = 0.0;
    bool loop = false;

    [[nodiscard]] double samplesPerBeat() const { return bpm > 0.0 ? rate * 60.0 / bpm : 0.0; }
};

namespace detail
{
inline juce::AudioBuffer<float> toStereo(const juce::AudioBuffer<float>& source)
{
    juce::AudioBuffer<float> out(2, source.getNumSamples());
    if (source.getNumChannels() == 0)
    {
        out.clear();
        return out;
    }
    out.copyFrom(0, 0, source, 0, 0, source.getNumSamples());
    out.copyFrom(1, 0, source, source.getNumChannels() > 1 ? 1 : 0, 0, source.getNumSamples());
    return out;
}

inline double besselI0(double x)
{
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 40; ++k)
    {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < sum * 1e-17)
            break;
    }
    return sum;
}

// Band-limited resampling with a Kaiser-windowed sinc. `ratio` is input samples per output sample; `outLen` output
// samples are made. Going down in rate, the cutoff moves down with it, so nothing above the new Nyquist folds back.
// `circular`: the input is one cycle of a loop (read around the ends); otherwise it is zero outside.
inline void resample(const juce::AudioBuffer<float>& in, juce::AudioBuffer<float>& out, double ratio, int outLen, bool circular)
{
    out.setSize(2, std::max(1, outLen));
    out.clear();
    const int n = in.getNumSamples();
    if (n == 0 || outLen <= 0)
        return;
    constexpr double beta = 10.0;        // about -100 dB stop band
    constexpr int zeroCrossings = 32;    // each side, at the cutoff
    const double cutoff = 0.5 * std::min(1.0, 1.0 / ratio) * 0.94; // cycles per input sample
    const double half = zeroCrossings / (2.0 * cutoff);            // filter half-width in input samples
    const int taps = static_cast<int>(std::ceil(half));
    const double norm = 1.0 / besselI0(beta);
    // The kernel is tabulated finely and read with linear interpolation.
    constexpr int perSample = 512;
    std::vector<float> table(static_cast<std::size_t>(taps * perSample + 2), 0.0f);
    for (std::size_t i = 0; i < table.size(); ++i)
    {
        const double d = static_cast<double>(i) / perSample;
        if (d >= half)
            break;
        const double x = 2.0 * cutoff * d;
        const double sinc = x == 0.0 ? 1.0 : std::sin(juce::MathConstants<double>::pi * x) / (juce::MathConstants<double>::pi * x);
        const double r = d / half;
        table[i] = static_cast<float>(2.0 * cutoff * sinc * besselI0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) * norm);
    }
    const auto kernel = [&table](double d) {
        const double at = std::abs(d) * perSample;
        const auto i = static_cast<std::size_t>(at);
        if (i + 1 >= table.size())
            return 0.0f;
        const float f = static_cast<float>(at - static_cast<double>(i));
        return table[i] + f * (table[i + 1] - table[i]);
    };
    for (int c = 0; c < 2; ++c)
    {
        const float* x = in.getReadPointer(std::min(c, in.getNumChannels() - 1));
        float* y = out.getWritePointer(c);
        for (int j = 0; j < outLen; ++j)
        {
            const double t = j * ratio;
            const int centre = static_cast<int>(std::floor(t));
            double acc = 0.0;
            for (int k = centre - taps + 1; k <= centre + taps; ++k)
            {
                float v;
                if (circular)
                    v = x[((k % n) + n) % n];
                else if (k >= 0 && k < n)
                    v = x[k];
                else
                    continue;
                acc += v * kernel(t - k);
            }
            y[j] = static_cast<float>(acc);
        }
    }
}

// One loop cycle `in` made exactly `outLen` samples long (circular), or copied when it already is.
inline void fitCycle(const juce::AudioBuffer<float>& in, juce::AudioBuffer<float>& out, int outLen)
{
    if (in.getNumSamples() == outLen)
    {
        out.makeCopyOf(in);
        return;
    }
    resample(in, out, static_cast<double>(in.getNumSamples()) / outLen, outLen, true);
}
} // namespace detail

inline std::unique_ptr<Rendered> renderForPlayback(const juce::AudioBuffer<float>& source, const PlaybackRequest& r)
{
    auto out = std::make_unique<Rendered>();
    out->rate = r.targetRate;
    out->semitones = r.semitones;
    if (source.getNumSamples() == 0 || r.sourceRate <= 0.0 || r.targetRate <= 0.0)
    {
        out->audio.setSize(2, 1);
        out->audio.clear();
        return out;
    }
    auto stereo = detail::toStereo(source);
    const double pitch = std::pow(2.0, r.semitones / 12.0);

    // ---- One-shot: resample ------------------------------------------------------------------------------------------
    if (r.sourceBpm <= 0.0 || r.sourceBeats <= 0.0)
    {
        if (r.reverse)
            stereo.reverse(0, stereo.getNumSamples());
        const double ratio = pitch * r.sourceRate / r.targetRate;
        if (std::abs(ratio - 1.0) < 1e-12)
            out->audio.makeCopyOf(stereo);
        else
            detail::resample(stereo, out->audio, ratio, std::max(1, static_cast<int>(std::floor(stereo.getNumSamples() / ratio))), false);
        const int fade = std::min(out->audio.getNumSamples(), static_cast<int>(0.005 * r.targetRate));
        out->audio.applyGainRamp(out->audio.getNumSamples() - fade, fade, 1.0f, 0.0f);
        return out;
    }

    // ---- Loop: the cycle from beat one, wrapped ----------------------------------------------------------------------
    const int fileLen = stereo.getNumSamples();
    const int loopLen = std::max(1, static_cast<int>(std::lround(r.sourceBeats * 60.0 / r.sourceBpm * r.sourceRate)));
    const int offset = static_cast<int>(std::lround(r.beatOneSeconds * r.sourceRate));
    juce::AudioBuffer<float> cycle(2, loopLen);
    for (int c = 0; c < 2; ++c)
    {
        const float* src = stereo.getReadPointer(c);
        float* dst = cycle.getWritePointer(c);
        for (int i = 0; i < loopLen; ++i)
        {
            const int at = offset + i;
            dst[i] = at < fileLen ? src[((at % fileLen) + fileLen) % fileLen] : 0.0f; // a loop shorter than its bars: silence
        }
    }
    if (r.reverse)
        cycle.reverse(0, loopLen);

    const int targetLen = std::max(1, static_cast<int>(std::lround(r.sourceBeats * 60.0 / r.targetBpm * r.targetRate)));
    out->bpm = r.targetBpm;
    out->beats = r.sourceBeats;
    out->loop = true;

    if (! r.stretchDrums)
    {
        // Resampled: the tempo change moves the pitch too; the key shift is then ignored.
        detail::fitCycle(cycle, out->audio, targetLen);
        return out;
    }

    // Nothing to stretch (the sample's own tempo and key): only the sample rate may change.
    const bool sameTempo = std::abs(r.targetBpm - r.sourceBpm) < 1e-9 * r.sourceBpm;
    if (sameTempo && std::abs(r.semitones) < 1e-9)
    {
        detail::fitCycle(cycle, out->audio, targetLen);
        return out;
    }

    // Circular padding on both sides, long enough for the stretch's pre-roll and tail.
    const int pad = std::max(static_cast<int>(0.35 * r.sourceRate), 8192);
    const int padded = loopLen + 2 * pad;
    juce::AudioBuffer<float> input(2, padded);
    for (int c = 0; c < 2; ++c)
    {
        const float* src = cycle.getReadPointer(c);
        float* dst = input.getWritePointer(c);
        for (int i = 0; i < padded; ++i)
            dst[i] = src[(((i - pad) % loopLen) + loopLen) % loopLen];
    }

    // The stretch works at the file's rate; the result is then resampled to the target rate.
    const int stretchedLen = std::max(1, static_cast<int>(std::lround(r.sourceBeats * 60.0 / r.targetBpm * r.sourceRate)));
    const double ratio = static_cast<double>(stretchedLen) / loopLen; // output samples per input sample
    const int outPadded = std::max(1, static_cast<int>(std::lround(padded * ratio)));
    juce::AudioBuffer<float> output(2, outPadded);
    output.clear();

    signalsmith::stretch::SignalsmithStretch<float> stretch(12345L); // fixed seed: the same render every time
    stretch.presetDefault(2, static_cast<float>(r.sourceRate));
    stretch.setTransposeFactor(static_cast<float>(pitch));
    const float* inPtrs[2] = { input.getReadPointer(0), input.getReadPointer(1) };
    float* outPtrs[2] = { output.getWritePointer(0), output.getWritePointer(1) };
    if (! stretch.exact(inPtrs, padded, outPtrs, outPadded))
    {
        // Too short for the stretch: fall back to resampling.
        detail::fitCycle(cycle, out->audio, targetLen);
        return out;
    }

    juce::AudioBuffer<float> stretched(2, stretchedLen);
    stretched.clear();
    const int from = static_cast<int>(std::lround(pad * ratio));
    for (int c = 0; c < 2; ++c)
        stretched.copyFrom(c, 0, output, c, std::min(from, outPadded - 1), std::min(stretchedLen, outPadded - from));
    detail::fitCycle(stretched, out->audio, targetLen);
    return out;
}
} // namespace nuvo::analysis
