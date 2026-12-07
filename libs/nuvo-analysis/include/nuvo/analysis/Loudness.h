#pragma once

// How loud a sample is, and where its sound starts: for level-matched auditioning (every sample previews at about
// the same loudness, so the loudest one doesn't win by being loud) and for starting one-shots at their first sound.
//
// Loudness follows ITU-R BS.1770-4 / EBU R128: K-weighting (a high shelf and a high-pass), mean square over 400 ms
// blocks every 100 ms, an absolute gate at -70 LUFS and a relative gate 10 LU below. A sample shorter than one block is
// measured as one block over its whole length. Mono is counted as dual mono (it plays on both sides).
//
// Cheap enough to run on every load (a few milliseconds for a long loop): nothing is stored in the library.

#include <algorithm>
#include <cmath>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

namespace nuvo::analysis
{
struct LoudnessReading
{
    double integrated = -100.0;   // LUFS, gated (-100: silence)
    double maxMomentary = -100.0; // LUFS, the loudest 400 ms block
    double peak = 0.0;            // sample peak, linear
};

namespace detail
{
struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    double process(double x)
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

// The two K-weighting stages for any sample rate (the BS.1770 filters, derived as in libebur128).
inline void kWeighting(double rate, Biquad& shelf, Biquad& highPass)
{
    const double pi = juce::MathConstants<double>::pi;
    {
        const double f0 = 1681.974450955533, gainDb = 3.999843853973347, q = 0.7071752369554196;
        const double k = std::tan(pi * f0 / rate);
        const double vh = std::pow(10.0, gainDb / 20.0);
        const double vb = std::pow(vh, 0.4996667741545416);
        const double a0 = 1.0 + k / q + k * k;
        shelf.b0 = (vh + vb * k / q + k * k) / a0;
        shelf.b1 = 2.0 * (k * k - vh) / a0;
        shelf.b2 = (vh - vb * k / q + k * k) / a0;
        shelf.a1 = 2.0 * (k * k - 1.0) / a0;
        shelf.a2 = (1.0 - k / q + k * k) / a0;
    }
    {
        const double f0 = 38.13547087602444, q = 0.5003270373238773;
        const double k = std::tan(pi * f0 / rate);
        const double a0 = 1.0 + k / q + k * k;
        highPass.b0 = 1.0;
        highPass.b1 = -2.0;
        highPass.b2 = 1.0;
        highPass.a1 = 2.0 * (k * k - 1.0) / a0;
        highPass.a2 = (1.0 - k / q + k * k) / a0;
    }
}

inline double toLufs(double meanSquare) { return meanSquare > 1.0e-12 ? -0.691 + 10.0 * std::log10(meanSquare) : -100.0; }
} // namespace detail

inline LoudnessReading measureLoudness(const juce::AudioBuffer<float>& audio, double rate)
{
    LoudnessReading out;
    const int n = audio.getNumSamples();
    const int channels = std::min(audio.getNumChannels(), 2);
    if (n <= 0 || channels <= 0 || rate <= 0.0)
        return out;

    // K-weighted power per sample, summed over the channels (mono counted twice).
    std::vector<double> power(static_cast<std::size_t>(n), 0.0);
    for (int c = 0; c < channels; ++c)
    {
        detail::Biquad shelf, highPass;
        detail::kWeighting(rate, shelf, highPass);
        const float* x = audio.getReadPointer(c);
        const double weight = channels == 1 ? 2.0 : 1.0;
        for (int i = 0; i < n; ++i)
        {
            out.peak = std::max(out.peak, static_cast<double>(std::abs(x[i])));
            const double y = highPass.process(shelf.process(x[i]));
            power[static_cast<std::size_t>(i)] += weight * y * y;
        }
    }

    const int block = static_cast<int>(std::lround(0.4 * rate));
    const int step = std::max(1, static_cast<int>(std::lround(0.1 * rate)));
    std::vector<double> blocks; // mean square of each block
    if (n <= block)
    {
        double sum = 0.0;
        for (double p : power)
            sum += p;
        blocks.push_back(sum / n);
    }
    else
    {
        std::vector<double> prefix(static_cast<std::size_t>(n) + 1, 0.0);
        for (int i = 0; i < n; ++i)
            prefix[static_cast<std::size_t>(i) + 1] = prefix[static_cast<std::size_t>(i)] + power[static_cast<std::size_t>(i)];
        for (int start = 0; start + block <= n; start += step)
            blocks.push_back((prefix[static_cast<std::size_t>(start + block)] - prefix[static_cast<std::size_t>(start)]) / block);
    }

    double maxBlock = 0.0;
    for (double b : blocks)
        maxBlock = std::max(maxBlock, b);
    out.maxMomentary = detail::toLufs(maxBlock);

    // Gating: absolute (-70 LUFS), then relative (10 LU below the mean of what passed).
    const double absGate = std::pow(10.0, (-70.0 + 0.691) / 10.0);
    double sum = 0.0;
    int count = 0;
    for (double b : blocks)
        if (b > absGate)
        {
            sum += b;
            ++count;
        }
    if (count == 0)
        return out;
    const double relGate = (sum / count) * std::pow(10.0, -10.0 / 10.0);
    sum = 0.0;
    count = 0;
    for (double b : blocks)
        if (b > absGate && b > relGate)
        {
            sum += b;
            ++count;
        }
    out.integrated = count > 0 ? detail::toLufs(sum / count) : -100.0;
    return out;
}

// The gain (linear) that brings a sample to `targetLufs`: loops by their integrated loudness, one-shots by their
// loudest 400 ms (a hit's tail would otherwise count against it). Never more than +12 dB, never less than -30 dB, and
// never so much that the sample peak goes over `peakCeilingDb`. 1 for silence.
inline float levelMatchGain(const LoudnessReading& r, bool loop, double targetLufs = -14.0, double peakCeilingDb = -1.0)
{
    const double level = loop ? r.integrated : r.maxMomentary;
    if (level <= -70.0 || r.peak <= 0.0)
        return 1.0f;
    double db = std::clamp(targetLufs - level, -30.0, 12.0);
    const double peakDb = 20.0 * std::log10(r.peak);
    db = std::min(db, std::max(0.0, peakCeilingDb - peakDb)); // boost only up to the ceiling; cuts are always fine
    return static_cast<float>(std::pow(10.0, db / 20.0));
}

// Where the sound starts: the first sample within 40 dB of the peak, less `prerollMs` (an attack begins a little
// before it crosses the threshold). 0 when the sound starts within `minSkipMs` of the beginning, or the sample is silent.
inline int firstSoundSample(const juce::AudioBuffer<float>& audio, double rate, double prerollMs = 1.0, double minSkipMs = 5.0)
{
    const int n = audio.getNumSamples();
    const int channels = audio.getNumChannels();
    float peak = 0.0f;
    for (int c = 0; c < channels; ++c)
        peak = std::max(peak, audio.getMagnitude(c, 0, n));
    if (peak < 1.0e-5f) // below -100 dBFS: silent
        return 0;
    const float threshold = peak * 0.01f;
    int first = n;
    for (int c = 0; c < channels; ++c)
    {
        const float* x = audio.getReadPointer(c);
        for (int i = 0; i < std::min(first, n); ++i)
            if (std::abs(x[i]) >= threshold)
            {
                first = i;
                break;
            }
    }
    const int start = std::max(0, first - static_cast<int>(std::lround(prerollMs * 0.001 * rate)));
    return start >= static_cast<int>(std::lround(minSkipMs * 0.001 * rate)) ? start : 0;
}
} // namespace nuvo::analysis
