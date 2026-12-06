#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "signalsmith-linear/fft.h"

namespace nevo::audio
{
// Finds the hits in a sound, placed to the sample (LOOP_EDITOR_PLAN.md W2; also DECK_TEMPO_PLAN.md's). Header-only,
// like KeyDetector. It allocates: run it on the message thread or a worker, never the audio thread.
//
//  1. Mono, decimated by d (1 below 32 kHz, 2 from 32 kHz, 4 from 64 kHz, 8 from 128 kHz) to ~22-24 kHz: each detector
//     sample is the mean of d samples over every channel; samples that aren't numbers count as 0.
//  2. Onset strength: spectral flux. FFT 256, hop 128, periodic Hann; bins 1 up to 8 kHz; each magnitude log-compressed
//     (ln(1 + 1000 |X| 2 / sum w)); a frame's flux is the sum of the rises from the frame before. Frame f starts at
//     (f - 2) * 128, so a hit on the very first sample still rises out of silence.
//  3. Peaks: flux > 6, flux > 1.5 x its mean over +-150 ms + 6 (summed fresh each time, no running sum), the strict
//     maximum over +-17 ms (ties: the earliest), at least 30 ms after the last one.
//  4. Placed to the millisecond: the 1 ms grid point near the frame where the spectrum just after it rises most above
//     the spectrum just before it (two 128-sample half-windows meeting at the point). This finds a new note at an
//     unchanged level as well as a drum hit.
//  5. Placed to the sample: an order-8 linear prediction fitted on the 20 ms that end 5 ms before; the onset is the
//     first sample within +-5 ms whose prediction error stands out (> 6 sigma, and >= a quarter of the largest).
//  6. A second onset within 60 ms of the last is kept only if the edge energy (squared first differences) over the
//     10 ms after it is more than twice that over the 10 ms before (a hat over a kick's tail, not a kick's own click).
//     Within 100 ms it must at least raise it (a decaying noise tail's spectrum jumps about from frame to frame and
//     can make a flux peak; a tail always falls, a hit adds). And no onset may halve it: a sound cut off at full
//     level (a file's end) is a stop, not a hit.
//
// Percussiveness: how much of all the flux stands above its surroundings at the onsets, scaled 0..1: about 0.25 share
// for a drum loop (1), 0.12 for a sung line, under 0.01 for a pad (0). >= 0.5 means a new loop starts in BEATS.
class TransientDetector
{
public:
    struct Result
    {
        std::vector<double> onsets; // source samples, ascending
        double percussiveness = 0.0;
        double share = 0.0;         // the flux share behind percussiveness
        bool cancelled = false;

        [[nodiscard]] bool isPercussive() const { return percussiveness >= 0.5; }
        [[nodiscard]] double firstOnset() const { return onsets.empty() ? -1.0 : onsets.front(); }
    };

    static constexpr int fftSize = 256;
    static constexpr int hop = 128;
    static constexpr double topHz = 8000.0;

    [[nodiscard]] static int decimationFor(double sampleRate)
    {
        return sampleRate >= 128000.0 ? 8 : sampleRate >= 64000.0 ? 4 : sampleRate >= 32000.0 ? 2 : 1;
    }

    [[nodiscard]] static Result detect(const juce::AudioBuffer<float>& audio, double sampleRate,
                                       const std::atomic<bool>* cancel = nullptr)
    {
        return detect(audio.getArrayOfReadPointers(), audio.getNumChannels(), audio.getNumSamples(), sampleRate, cancel);
    }

    [[nodiscard]] static Result detect(const float* const* channels, int numChannels, int numSamples, double sampleRate,
                                       const std::atomic<bool>* cancel = nullptr)
    {
        Result result;
        if (channels == nullptr || numChannels <= 0 || numSamples <= 0 || ! (sampleRate > 0.0))
            return result;

        const int d = decimationFor(sampleRate);
        const double detRate = sampleRate / d;
        const auto x = detectorSignal(channels, numChannels, numSamples, d);
        const int n = static_cast<int>(x.size());

        const auto flux = spectralFlux(x, detRate, cancel);
        if (isCancelled(cancel))
        {
            result.cancelled = true;
            return result;
        }

        double hp = 0.0;
        const auto peaks = pickPeaks(flux, detRate / hop, hp);
        double fluxSum = 0.0;
        for (const double f : flux)
            fluxSum += f;
        result.share = fluxSum > 0.0 ? hp / fluxSum : 0.0;
        result.percussiveness = std::clamp((result.share - 0.06) / 0.28, 0.0, 1.0);

        const int ms = std::max(1, static_cast<int>(std::lround(detRate / 1000.0)));
        const int dupWindow = static_cast<int>(std::lround(0.060 * detRate));
        const int tailWindow = static_cast<int>(std::lround(0.100 * detRate));
        const int edgeWindow = std::max(2, static_cast<int>(std::lround(0.010 * detRate)));
        Refiner refiner(x, detRate);
        int last = -1;
        for (const int frame : peaks)
        {
            if (isCancelled(cancel))
            {
                result.cancelled = true;
                result.onsets.clear();
                return result;
            }
            const int coarse = refiner.toMillisecond(frame, ms);
            const int fine = refiner.toSample(coarse);
            if (fine <= last || fine < 0 || fine >= n)
                continue;
            // A stop isn't a hit: a sound cut off at full level (a file's last samples) smears its spectrum and rises
            // in the bins it didn't fill, so an onset must not halve the edge energy.
            if (edgeEnergy(x, fine, fine + edgeWindow) < 0.5 * edgeEnergy(x, fine - edgeWindow, fine))
                continue;
            const double rise = edgeEnergy(x, fine, fine + edgeWindow) / std::max(1.0e-30, edgeEnergy(x, fine - edgeWindow, fine));
            if (last >= 0 && fine - last < dupWindow && rise <= 2.0)
                continue;
            if (last >= 0 && fine - last < tailWindow && rise <= 1.0)
                continue; // a peak in a hit's decaying noise, not a new hit
            last = fine;
            result.onsets.push_back(static_cast<double>(fine) * d);
        }
        return result;
    }

private:
    [[nodiscard]] static bool isCancelled(const std::atomic<bool>* cancel)
    {
        return cancel != nullptr && cancel->load(std::memory_order_relaxed);
    }

    [[nodiscard]] static std::vector<float> detectorSignal(const float* const* channels, int numChannels, int numSamples,
                                                           int d)
    {
        std::vector<float> x(static_cast<std::size_t>((numSamples + d - 1) / d));
        const double scale = 1.0 / (static_cast<double>(numChannels) * d);
        for (std::size_t j = 0; j < x.size(); ++j)
        {
            double sum = 0.0;
            for (int k = 0; k < d; ++k)
            {
                const int i = static_cast<int>(j) * d + k;
                if (i >= numSamples)
                    break;
                for (int c = 0; c < numChannels; ++c)
                    if (const float v = channels[c][i]; std::isfinite(v))
                        sum += v;
            }
            x[j] = static_cast<float>(sum * scale);
        }
        return x;
    }

    [[nodiscard]] static int topBin(int size, double detRate)
    {
        return std::min(size / 2, static_cast<int>(std::ceil(topHz * size / detRate)));
    }

    [[nodiscard]] static std::vector<double> spectralFlux(const std::vector<float>& x, double detRate,
                                                          const std::atomic<bool>* cancel)
    {
        const int n = static_cast<int>(x.size());
        const int frames = (n + hop - 1) / hop + 2;
        const int top = topBin(fftSize, detRate);

        std::vector<double> window(fftSize);
        double windowSum = 0.0;
        for (int i = 0; i < fftSize; ++i)
        {
            window[static_cast<std::size_t>(i)] = 0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * i / fftSize);
            windowSum += window[static_cast<std::size_t>(i)];
        }
        const double gain = 1000.0 * 2.0 / windowSum;

        signalsmith::linear::Pow2RealFFT<double> fft(fftSize);
        std::vector<double> frame(fftSize);
        std::vector<std::complex<double>> spectrum(fftSize / 2);
        std::vector<double> level(static_cast<std::size_t>(top)), previous(static_cast<std::size_t>(top), 0.0);
        std::vector<double> flux(static_cast<std::size_t>(frames), 0.0);

        for (int f = 0; f < frames; ++f)
        {
            if ((f & 4095) == 0 && isCancelled(cancel))
                return flux;
            const int start = (f - 2) * hop;
            for (int i = 0; i < fftSize; ++i)
            {
                const int at = start + i;
                frame[static_cast<std::size_t>(i)] = at >= 0 && at < n ? x[static_cast<std::size_t>(at)] * window[static_cast<std::size_t>(i)] : 0.0;
            }
            fft.fft(frame.data(), spectrum.data());
            double rise = 0.0;
            for (int k = 1; k < top; ++k)
            {
                const double l = std::log1p(gain * std::abs(spectrum[static_cast<std::size_t>(k)]));
                rise += std::max(0.0, l - previous[static_cast<std::size_t>(k)]);
                level[static_cast<std::size_t>(k)] = l;
            }
            flux[static_cast<std::size_t>(f)] = f == 0 ? 0.0 : rise;
            std::swap(level, previous);
        }
        return flux;
    }

    [[nodiscard]] static std::vector<int> pickPeaks(const std::vector<double>& flux, double frameRate, double& hp)
    {
        const int frames = static_cast<int>(flux.size());
        const int meanHalf = static_cast<int>(std::lround(0.150 * frameRate));
        const int maxHalf = std::max(1, static_cast<int>(std::lround(0.017 * frameRate)));
        const int gap = static_cast<int>(std::lround(0.030 * frameRate));
        std::vector<int> peaks;
        int lastPeak = -1000000;

        for (int f = 1; f < frames; ++f)
        {
            const double v = flux[static_cast<std::size_t>(f)];
            if (v <= 6.0 || f - lastPeak < gap)
                continue;
            bool isMax = true;
            for (int k = std::max(0, f - maxHalf); k <= std::min(frames - 1, f + maxHalf) && isMax; ++k)
                if (k != f && (k < f ? flux[static_cast<std::size_t>(k)] >= v : flux[static_cast<std::size_t>(k)] > v))
                    isMax = false; // strict maximum; a tie goes to the earliest frame
            if (! isMax)
                continue;
            double sum = 0.0;
            const int lo = std::max(0, f - meanHalf), hi = std::min(frames - 1, f + meanHalf);
            for (int k = lo; k <= hi; ++k)
                sum += flux[static_cast<std::size_t>(k)];
            const double mean = sum / (hi - lo + 1);
            if (v <= 1.5 * mean + 6.0)
                continue;
            hp += v - mean;
            peaks.push_back(f);
            lastPeak = f;
        }
        return peaks;
    }

    [[nodiscard]] static double edgeEnergy(const std::vector<float>& x, int from, int to)
    {
        double sum = 0.0;
        for (int i = std::max(1, from); i < std::min(static_cast<int>(x.size()), to); ++i)
        {
            const double dx = static_cast<double>(x[static_cast<std::size_t>(i)]) - x[static_cast<std::size_t>(i - 1)];
            sum += dx * dx;
        }
        return sum;
    }

    // Steps 4 and 5, with their buffers made once.
    class Refiner
    {
    public:
        Refiner(const std::vector<float>& signal, double rate)
            : x(signal), detRate(rate), fft(half), top(topBin(half, rate)),
              after(half), before(half), afterSpectrum(half / 2), beforeSpectrum(half / 2), taper(half)
        {
            for (int i = 0; i < half; ++i)
            {
                const double c = std::cos(juce::MathConstants<double>::pi * (i + 0.5) / (2.0 * half));
                taper[static_cast<std::size_t>(i)] = c * c; // falls away from the point
            }
        }

        // The 1 ms grid point (absolute detector index) near frame `frame` where the spectrum rises most.
        [[nodiscard]] int toMillisecond(int frame, int ms)
        {
            const int end = (frame - 2) * hop + fftSize; // the frame's right edge
            const int first = static_cast<int>(std::ceil(static_cast<double>(end - 2 * hop) / ms)) * ms;
            int best = std::max(0, end - hop);
            double bestRise = -1.0;
            for (int j = first; j <= end + hop; j += ms)
            {
                const double r = rise(j);
                if (r > bestRise)
                {
                    bestRise = r;
                    best = j;
                }
            }
            return best;
        }

        // The first sample within +-5 ms of `jc` that an order-8 prediction from the 20 ms before can't explain.
        [[nodiscard]] int toSample(int jc) const
        {
            const int n = static_cast<int>(x.size());
            const int fiveMs = std::max(1, static_cast<int>(std::lround(0.005 * detRate)));
            const int fitLength = std::max(order * 4, static_cast<int>(std::lround(0.020 * detRate)));
            const int fitEnd = jc - fiveMs;
            const int fitStart = fitEnd - fitLength;
            const int lo = std::max(0, jc - fiveMs), hi = std::min(n - 1, jc + fiveMs);
            if (fitStart - order < 0 || jc + fiveMs >= n)
                return jc; // too near the edge to fit

            double r[order + 1] = {};
            for (int k = 0; k <= order; ++k)
                for (int i = fitStart + k; i < fitEnd; ++i)
                    r[k] += static_cast<double>(x[static_cast<std::size_t>(i)]) * x[static_cast<std::size_t>(i - k)];

            if (r[0] <= 1.0e-12)
            {
                // Silence before: the first sound.
                for (int i = lo; i <= hi; ++i)
                    if (std::abs(x[static_cast<std::size_t>(i)]) > 1.0e-5f)
                        return i;
                return jc;
            }
            r[0] *= 1.000001; // a little white noise keeps a pure sine's fit stable

            double a[order + 1] = { 1.0 };
            if (! levinson(r, a))
                return jc;

            const auto residual = [this, &a](int i)
            {
                double e = x[static_cast<std::size_t>(i)];
                for (int k = 1; k <= order; ++k)
                    e += a[k] * x[static_cast<std::size_t>(i - k)];
                return e;
            };

            double power = 0.0;
            for (int i = fitStart; i < fitEnd; ++i)
            {
                const double e = residual(i);
                power += e * e;
            }
            const double sigma = std::sqrt(power / (fitEnd - fitStart));

            double peak = 0.0;
            for (int i = std::max(lo, order); i <= hi; ++i)
                peak = std::max(peak, std::abs(residual(i)));
            if (peak <= 6.0 * sigma)
                return jc;
            const double threshold = std::max(6.0 * sigma, 0.25 * peak);
            for (int i = std::max(lo, order); i <= hi; ++i)
                if (std::abs(residual(i)) >= threshold)
                    return i;
            return jc;
        }

    private:
        static constexpr int half = 128;
        static constexpr int order = 8;

        // The spectral rise across point j: two 128-sample half-windows meeting at it.
        [[nodiscard]] double rise(int j)
        {
            const int n = static_cast<int>(x.size());
            for (int i = 0; i < half; ++i)
            {
                const int ia = j + i, ib = j - 1 - i; // both walk away from the point
                after[static_cast<std::size_t>(i)] = ia >= 0 && ia < n ? x[static_cast<std::size_t>(ia)] * taper[static_cast<std::size_t>(i)] : 0.0;
                before[static_cast<std::size_t>(half - 1 - i)] = ib >= 0 && ib < n ? x[static_cast<std::size_t>(ib)] * taper[static_cast<std::size_t>(i)] : 0.0;
            }
            fft.fft(after.data(), afterSpectrum.data());
            fft.fft(before.data(), beforeSpectrum.data());
            double sum = 0.0;
            for (int k = 1; k < top; ++k)
                sum += std::max(0.0, std::log1p(31.25 * std::abs(afterSpectrum[static_cast<std::size_t>(k)]))
                                         - std::log1p(31.25 * std::abs(beforeSpectrum[static_cast<std::size_t>(k)])));
            return sum;
        }

        // Levinson-Durbin: a[0] = 1, e(i) = x(i) + sum a[k] x(i - k). False if the fit breaks down.
        static bool levinson(const double (&r)[order + 1], double (&a)[order + 1])
        {
            double error = r[0];
            double tmp[order + 1] = {};
            for (int m = 1; m <= order; ++m)
            {
                double acc = r[m];
                for (int k = 1; k < m; ++k)
                    acc += a[k] * r[m - k];
                const double reflection = -acc / error;
                for (int k = 1; k < m; ++k)
                    tmp[k] = a[k] + reflection * a[m - k];
                for (int k = 1; k < m; ++k)
                    a[k] = tmp[k];
                a[m] = reflection;
                error *= 1.0 - reflection * reflection;
                if (! (error > 0.0))
                    return false;
            }
            return true;
        }

        const std::vector<float>& x;
        double detRate;
        signalsmith::linear::Pow2RealFFT<double> fft;
        int top;
        std::vector<double> after, before;
        std::vector<std::complex<double>> afterSpectrum, beforeSpectrum;
        std::vector<double> taper;
    };
};
} // namespace nevo::audio
