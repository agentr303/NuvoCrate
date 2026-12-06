#include <nuvo/analysis/SampleAnalyzer.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <numeric>

#include <nuvo/analysis/BpmDetector.h>
#include <nuvo/analysis/EnergyScore.h>
#include <nuvo/analysis/TransientDetector.h>
#include <nuvo/analysis/rk/KeyAnalyzer.h>
#include <nuvo/analysis/rk/SpiralAnalyzer.h>

#include "signalsmith-linear/fft.h"

namespace nuvo::analysis
{
namespace
{
bool cancelled(const AnalysisOptions& o) { return o.cancel != nullptr && o.cancel->load(std::memory_order_relaxed); }

std::vector<float> toMono(const juce::AudioBuffer<float>& audio, int numSamples)
{
    std::vector<float> mono(static_cast<std::size_t>(numSamples), 0.0f);
    const int channels = audio.getNumChannels();
    if (channels == 0)
        return mono;
    const float scale = 1.0f / static_cast<float>(channels);
    for (int c = 0; c < channels; ++c)
    {
        const float* src = audio.getReadPointer(c);
        for (int i = 0; i < numSamples; ++i)
        {
            const float v = src[i];
            mono[static_cast<std::size_t>(i)] += std::isfinite(v) ? v * scale : 0.0f;
        }
    }
    return mono;
}

// A loop shorter than `minSeconds`, repeated until it isn't: the tempo stages need a few seconds of audio (BpmDetector
// returns nothing under 2 s, and a one-bar loop at 124 BPM is 1.94 s), and a loop repeated is exactly what it plays as.
juce::AudioBuffer<float> tiled(const juce::AudioBuffer<float>& audio, int numSamples, double sampleRate, double minSeconds)
{
    const int target = static_cast<int>(std::ceil(minSeconds * sampleRate));
    const int copies = numSamples >= target ? 1 : (target + numSamples - 1) / juce::jmax(1, numSamples);
    juce::AudioBuffer<float> out(audio.getNumChannels(), numSamples * copies);
    for (int k = 0; k < copies; ++k)
        for (int c = 0; c < audio.getNumChannels(); ++c)
            out.copyFrom(c, k * numSamples, audio, c, 0, numSamples);
    return out;
}

std::array<std::uint8_t, 256> makeOverview(const std::vector<float>& mono)
{
    std::array<std::uint8_t, 256> out {};
    const auto n = mono.size();
    if (n == 0)
        return out;
    float peak = 1.0e-9f;
    std::array<float, 256> bins {};
    for (std::size_t b = 0; b < 256; ++b)
    {
        const std::size_t from = b * n / 256, to = std::max(from + 1, (b + 1) * n / 256);
        float m = 0.0f;
        for (std::size_t i = from; i < to && i < n; ++i)
            m = std::max(m, std::abs(mono[i]));
        bins[b] = m;
        peak = std::max(peak, m);
    }
    for (std::size_t b = 0; b < 256; ++b)
        out[b] = static_cast<std::uint8_t>(std::lround(255.0 * std::sqrt(std::clamp(bins[b] / peak, 0.0f, 1.0f))));
    return out;
}

// The "find similar" vector (phase 4). Every value is a ratio or a normalised log, so loudness and sample rate don't
// move it. 0-19: share of energy in 20 log-spaced bands from 40 Hz to 16 kHz (square-rooted, so quiet bands still
// count); 20 centroid, 21 85 % roll-off, 22 / 23 spectral flatness mean / spread, 24 hits per second, 25
// percussiveness, 26 attack time, 27 how long it stays within 20 dB of its peak, 28 duration, 29 low share, 30 bright
// share, 31 sustain (the last three from NuvoDeck's EnergyScore).
std::array<float, 32> makeFeatures(const std::vector<float>& mono, double sampleRate, double percussiveness,
                                   double onsetsPerSecond, const nevo::library::energy::Features& energy)
{
    std::array<float, 32> f {};
    constexpr int size = 2048, hop = 1024;
    const int n = static_cast<int>(mono.size());
    if (n < 64 || sampleRate <= 0.0)
        return f;

    signalsmith::linear::Pow2RealFFT<float> fft(size);
    std::vector<float> window(size), frame(size);
    for (int i = 0; i < size; ++i)
        window[static_cast<std::size_t>(i)] = 0.5f - 0.5f * std::cos(2.0f * juce::MathConstants<float>::pi * static_cast<float>(i) / size);
    std::vector<std::complex<float>> spectrum(size / 2 + 1);

    constexpr int bands = 20;
    const double lowHz = 40.0, highHz = std::min(16000.0, 0.48 * sampleRate);
    std::array<double, bands> bandSum {};
    double centroidSum = 0.0, rolloffSum = 0.0, flatSum = 0.0, flatSq = 0.0, weightSum = 0.0;
    int frames = 0;
    const double binHz = sampleRate / size;

    for (int start = 0; start < std::max(1, n - size / 2); start += hop)
    {
        for (int i = 0; i < size; ++i)
        {
            const int at = start + i;
            frame[static_cast<std::size_t>(i)] = at < n ? mono[static_cast<std::size_t>(at)] * window[static_cast<std::size_t>(i)] : 0.0f;
        }
        fft.fft(frame.data(), spectrum.data());
        double total = 0.0, weighted = 0.0, logSum = 0.0;
        std::array<double, bands> b {};
        int counted = 0;
        std::vector<double> power(size / 2, 0.0);
        for (int k = 1; k < size / 2; ++k)
        {
            const double hz = k * binHz;
            const double p = std::norm(std::complex<double>(spectrum[static_cast<std::size_t>(k)]));
            power[static_cast<std::size_t>(k)] = p;
            if (hz < lowHz || hz > highHz)
                continue;
            total += p;
            weighted += p * hz;
            logSum += std::log(p + 1.0e-20);
            ++counted;
            const int band = std::clamp(static_cast<int>(bands * std::log(hz / lowHz) / std::log(highHz / lowHz)), 0, bands - 1);
            b[static_cast<std::size_t>(band)] += p;
        }
        if (total < 1.0e-12 || counted == 0)
            continue;
        const double weight = std::sqrt(total); // louder frames count more
        for (int i = 0; i < bands; ++i)
            bandSum[static_cast<std::size_t>(i)] += weight * b[static_cast<std::size_t>(i)] / total;
        const double centroid = weighted / total;
        double acc = 0.0, rolloff = highHz;
        for (int k = 1; k < size / 2; ++k)
        {
            const double hz = k * binHz;
            if (hz < lowHz || hz > highHz)
                continue;
            acc += power[static_cast<std::size_t>(k)];
            if (acc >= 0.85 * total)
            {
                rolloff = hz;
                break;
            }
        }
        const double flatness = std::exp(logSum / counted) / (total / counted);
        const auto logHz = [lowHz](double hz) { return std::log2(std::max(hz, lowHz) / lowHz) / 9.0; };
        centroidSum += weight * logHz(centroid);
        rolloffSum += weight * logHz(rolloff);
        flatSum += weight * flatness;
        flatSq += weight * flatness * flatness;
        weightSum += weight;
        ++frames;
    }
    if (frames > 0 && weightSum > 0.0)
    {
        for (int i = 0; i < bands; ++i)
            f[static_cast<std::size_t>(i)] = static_cast<float>(std::sqrt(bandSum[static_cast<std::size_t>(i)] / weightSum));
        f[20] = static_cast<float>(centroidSum / weightSum);
        f[21] = static_cast<float>(rolloffSum / weightSum);
        const double fm = flatSum / weightSum;
        f[22] = static_cast<float>(fm);
        f[23] = static_cast<float>(std::sqrt(std::max(0.0, flatSq / weightSum - fm * fm)));
    }
    f[24] = static_cast<float>(std::clamp(onsetsPerSecond / 10.0, 0.0, 1.0));
    f[25] = static_cast<float>(percussiveness);

    // Envelope: attack (to the peak) and how long it stays within 20 dB of it.
    int peakAt = 0;
    float peak = 0.0f;
    for (int i = 0; i < n; ++i)
        if (const float a = std::abs(mono[static_cast<std::size_t>(i)]); a > peak)
        {
            peak = a;
            peakAt = i;
        }
    const double attackMs = 1000.0 * peakAt / sampleRate;
    f[26] = static_cast<float>(std::clamp(std::log10(1.0 + attackMs) / 3.5, 0.0, 1.0));
    const int block = std::max(1, static_cast<int>(sampleRate * 0.01));
    int loudBlocks = 0, blocks = 0;
    for (int s = 0; s < n; s += block, ++blocks)
    {
        float m = 0.0f;
        for (int i = s; i < std::min(n, s + block); ++i)
            m = std::max(m, std::abs(mono[static_cast<std::size_t>(i)]));
        if (m >= 0.1f * peak)
            ++loudBlocks;
    }
    f[27] = blocks > 0 ? static_cast<float>(loudBlocks) / static_cast<float>(blocks) : 0.0f;
    f[28] = static_cast<float>(std::clamp(std::log2(n / sampleRate + 0.05) / 6.0 + 0.5, 0.0, 1.0));
    f[29] = static_cast<float>(energy.lowShare);
    f[30] = static_cast<float>(energy.brightShare);
    f[31] = static_cast<float>(energy.sustain);
    return f;
}

struct KeyReading
{
    rk::KeySummary summary;
    int chord = -1;
};

KeyReading readKey(const std::vector<float>& mono, double sampleRate, int channels)
{
    KeyReading out;
    rk::KeyAnalyzer analyzer;
    analyzer.prepare(sampleRate);
    rk::HostPosition none;
    constexpr int block = 4096;
    const int n = static_cast<int>(mono.size());
    for (int i = 0; i < n; i += block)
    {
        const int len = std::min(block, n - i);
        double energy = 0.0;
        for (int k = 0; k < len; ++k)
            energy += static_cast<double>(mono[static_cast<std::size_t>(i + k)]) * mono[static_cast<std::size_t>(i + k)];
        analyzer.process(mono.data() + i, len, none, energy * channels, channels, true);
    }
    analyzer.finish();
    out.summary = analyzer.computeSummary();
    out.chord = analyzer.currentChord();
    return out;
}

double keyConfidence(const rk::KeySummary& s)
{
    if (! s.valid)
        return 0.0;
    // Pearson r of the winner, and its lead over the runner-up (0.05 is a clear lead for this profile pair).
    return std::clamp(0.6 * std::clamp((s.r - 0.3) / 0.5, 0.0, 1.0) + 0.4 * std::clamp((s.r - s.r2) / 0.05, 0.0, 1.0), 0.0, 1.0);
}

bool octaveRelated(double a, double b, double tolerance)
{
    if (a <= 0.0 || b <= 0.0)
        return false;
    for (double ratio : { 0.5, 1.0, 2.0 })
        if (std::abs(a / (b * ratio) - 1.0) <= tolerance)
            return true;
    return false;
}
} // namespace

// ---------------------------------------------------------------------------------------------------------------------
juce::String noteNameWithOctave(double midi)
{
    if (midi < 0.0)
        return {};
    static const char* names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const int note = static_cast<int>(std::lround(midi));
    return juce::String(names[((note % 12) + 12) % 12]) + juce::String(note / 12 - 1);
}

juce::String centsText(double midi)
{
    if (midi < 0.0)
        return {};
    const int cents = static_cast<int>(std::lround(100.0 * (midi - std::round(midi))));
    if (std::abs(cents) <= 2)
        return {};
    return (cents > 0 ? "+" : juce::String(juce::CharPointer_UTF8("\xe2\x88\x92"))) + juce::String(std::abs(cents)) + " ct";
}

// ---------------------------------------------------------------------------------------------------------------------
LoopTempo loopTempoFromLength(const juce::AudioBuffer<float>& audio, double sampleRate, double durationSeconds,
                              double detected, double hintBpm, double rangeLow, int beatsPerBar)
{
    LoopTempo out;
    if (durationSeconds <= 0.0)
        return out;

    // Whole bars (and the half-bar two-beat loop) that make a tempo from 40 to 250 BPM.
    const std::vector<double> beatsList = beatsPerBar == 3 ? std::vector<double> { 3, 6, 12, 24, 48, 96, 192 }
                                                           : std::vector<double> { 2, 4, 8, 16, 32, 64, 128, 256 };
    struct Candidate
    {
        double bpm, beats;
    };
    std::vector<Candidate> candidates;
    for (double beats : beatsList)
    {
        if (beats <= 0.0)
            continue;
        const double bpm = beats * 60.0 / durationSeconds;
        if (bpm >= 40.0 && bpm <= 250.0)
            candidates.push_back({ bpm, beats });
    }

    const auto nearest = [&candidates](double target, double& relError) -> const Candidate* {
        const Candidate* best = nullptr;
        relError = 1.0e9;
        for (const auto& c : candidates)
            if (const double e = std::abs(std::log(c.bpm / target)); e < relError)
            {
                relError = e;
                best = &c;
            }
        return best;
    };

    // 1. The file name or metadata names a tempo that is a whole-bar reading of the length (within 2 %): take it, but
    //    only if the audio doesn't contradict it (the detected tempo is in a simple octave relation to it, or absent).
    if (hintBpm > 0.0)
    {
        double err = 0.0;
        if (const auto* c = nearest(hintBpm, err); c != nullptr && err < 0.02
                                                   && (detected <= 0.0 || octaveRelated(detected, c->bpm, 0.04)))
        {
            out.bpm = c->bpm;
            out.beats = c->beats;
            out.wholeBars = std::fmod(c->beats, beatsPerBar) < 1.0e-9;
            out.confidence = detected > 0.0 ? 0.97 : 0.85;
            out.source = "file name";
            return out;
        }
    }

    // 2. The detected tempo, folded into the tempo range, against the whole-bar readings.
    if (detected > 0.0)
    {
        const double folded = nevo::audio::BpmDetector::foldIntoRange(detected, rangeLow);
        // With a hint in another octave of the same tempo, the hint names the octave.
        const double target = (hintBpm > 0.0 && octaveRelated(hintBpm, folded, 0.04)) ? hintBpm : folded;
        double err = 0.0;
        const auto* c = nearest(target, err);
        if (c != nullptr && err < 0.04)
        {
            // The comb must not prefer the detected tempo clearly over the length's reading (a non-loop that happens
            // to land near a whole-bar length).
            const double combCandidate = nevo::audio::BpmDetector::combScore(audio, sampleRate, c->bpm);
            const double combDetected = nevo::audio::BpmDetector::combScore(audio, sampleRate, target);
            if (combDetected <= 0.0 || combCandidate >= 0.8 * combDetected)
            {
                out.bpm = c->bpm;
                out.beats = c->beats;
                out.wholeBars = std::fmod(c->beats, beatsPerBar) < 1.0e-9;
                out.confidence = std::clamp(1.0 - err / 0.04, 0.0, 1.0) * 0.5 + 0.45;
                out.source = "analysis";
                return out;
            }
        }
        out.bpm = target;
        out.beats = durationSeconds * target / 60.0;
        out.wholeBars = false;
        out.confidence = 0.4;
        out.source = "analysis";
        return out;
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------
RootReading oneShotRoot(const juce::AudioBuffer<float>& audio, double sampleRate)
{
    RootReading out;
    const int n = std::min(audio.getNumSamples(), static_cast<int>(sampleRate * 4.0)); // the first 4 s is the body
    if (n <= 0 || sampleRate <= 0.0)
        return out;
    auto mono = toMono(audio, n);
    // Lead-in of silence so YIN has its history from the first sample on (it reads nothing before 8192 samples).
    std::vector<float> padded(8192, 0.0f);
    padded.insert(padded.end(), mono.begin(), mono.end());
    padded.resize(padded.size() + static_cast<std::size_t>(sampleRate * 0.1), 0.0f);

    float peak = 0.0f;
    int peakAt = 0;
    for (int i = 0; i < n; ++i)
        if (std::abs(mono[static_cast<std::size_t>(i)]) > peak)
        {
            peak = std::abs(mono[static_cast<std::size_t>(i)]);
            peakAt = i;
        }
    if (peak < 1.0e-4f)
        return out;
    const juce::int64 bodyFrom = 8192 + peakAt + static_cast<juce::int64>(0.02 * sampleRate); // past the attack

    rk::SpiralAnalyzer spiral;
    spiral.prepare(sampleRate);
    struct Vote
    {
        double midi, weight;
    };
    std::vector<Vote> yin, grouped;
    constexpr int block = 256;
    juce::int64 pushed = 0;
    for (std::size_t i = 0; i < padded.size(); i += block)
    {
        const int len = static_cast<int>(std::min<std::size_t>(block, padded.size() - i));
        const bool ready = spiral.push(padded.data() + i, len);
        pushed += len;
        if (! ready || pushed < bodyFrom || pushed > 8192 + n)
            continue;
        const auto p = spiral.pitch();
        if (p.valid && p.clarity >= 0.7f)
            yin.push_back({ p.midi, p.clarity * std::max(0.05f, spiral.inputLevel()) });
        // Grouped notes: the loudest steady one.
        const auto& notes = spiral.notes();
        const rk::Note* best = nullptr;
        for (const auto& note : notes)
            if (note.stability >= 0.4f && (best == nullptr || note.level > best->level))
                best = &note;
        if (best != nullptr)
            grouped.push_back({ best->midi, best->level });
    }

    const auto weightedMedian = [](std::vector<Vote> votes, double& agreement) {
        std::sort(votes.begin(), votes.end(), [](const Vote& a, const Vote& b) { return a.midi < b.midi; });
        double total = 0.0;
        for (const auto& v : votes)
            total += v.weight;
        double acc = 0.0, median = votes.front().midi;
        for (const auto& v : votes)
        {
            acc += v.weight;
            if (acc >= 0.5 * total)
            {
                median = v.midi;
                break;
            }
        }
        double near = 0.0;
        for (const auto& v : votes)
            if (std::abs(v.midi - median) <= 0.5)
                near += v.weight;
        agreement = total > 0.0 ? near / total : 0.0;
        return median;
    };

    if (yin.size() >= 3)
    {
        double agreement = 0.0;
        const double median = weightedMedian(yin, agreement);
        if (agreement >= 0.5)
        {
            out.midi = median;
            out.confidence = std::clamp(agreement, 0.0, 1.0);
            return out;
        }
    }
    if (grouped.size() >= 3)
    {
        double agreement = 0.0;
        const double median = weightedMedian(grouped, agreement);
        if (agreement >= 0.6)
        {
            out.midi = median;
            out.confidence = 0.8 * agreement;
        }
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------
std::array<std::uint8_t, 256> makeTone(const std::vector<float>& mono, double sampleRate)
{
    std::array<std::uint8_t, 256> out {};
    const auto n = static_cast<std::int64_t>(mono.size());
    if (n < 32 || sampleRate <= 0.0)
        return out;
    constexpr int size = 2048, maxFrames = 4;
    signalsmith::linear::Pow2RealFFT<float> fft(size);
    std::vector<float> window(size), frame(size);
    for (int i = 0; i < size; ++i)
        window[static_cast<std::size_t>(i)] = 0.5f - 0.5f * std::cos(2.0f * juce::MathConstants<float>::pi * static_cast<float>(i) / size);
    std::vector<std::complex<float>> spectrum(size / 2 + 1);
    const double lowHz = 40.0, highHz = std::min(12000.0, 0.48 * sampleRate), binHz = sampleRate / size;
    const int k0 = std::max(1, static_cast<int>(std::ceil(lowHz / binHz)));
    const int k1 = std::min(size / 2 - 1, static_cast<int>(std::floor(highHz / binHz)));
    if (k1 <= k0)
        return out;
    std::vector<double> position(static_cast<std::size_t>(k1 + 1), 0.0), mags(static_cast<std::size_t>(k1 + 1), 0.0);
    for (int k = k0; k <= k1; ++k) // 0 at 40 Hz, 1 at 12 kHz
        position[static_cast<std::size_t>(k)] = std::clamp(std::log(k * binHz / lowHz) / std::log(highHz / lowHz), 0.0, 1.0);

    float globalPeak = 0.0f;
    for (float v : mono)
        globalPeak = std::max(globalPeak, std::abs(v));
    if (globalPeak < 1.0e-6f)
        return out;

    for (std::int64_t b = 0; b < 256; ++b)
    {
        const std::int64_t from = b * n / 256, to = std::max(from + 1, (b + 1) * n / 256);
        float colPeak = 0.0f;
        for (std::int64_t i = from; i < to && i < n; ++i)
            colPeak = std::max(colPeak, std::abs(mono[static_cast<std::size_t>(i)]));
        if (colPeak < globalPeak * 0.003f) // under -50 dB of the sample's peak: no colour to speak of
            continue;
        const int frames = static_cast<int>(std::clamp<std::int64_t>((to - from) / size, 1, maxFrames));
        std::fill(mags.begin(), mags.end(), 0.0);
        for (int f = 0; f < frames; ++f)
        {
            const std::int64_t centre = from + static_cast<std::int64_t>((f + 0.5) * static_cast<double>(to - from) / frames);
            const std::int64_t start = centre - size / 2;
            for (int i = 0; i < size; ++i)
            {
                const std::int64_t at = start + i;
                frame[static_cast<std::size_t>(i)] = at >= 0 && at < n ? mono[static_cast<std::size_t>(at)] * window[static_cast<std::size_t>(i)] : 0.0f;
            }
            fft.fft(frame.data(), spectrum.data());
            for (int k = k0; k <= k1; ++k)
                mags[static_cast<std::size_t>(k)] += std::abs(spectrum[static_cast<std::size_t>(k)]);
        }
        double top = 0.0;
        for (int k = k0; k <= k1; ++k)
            top = std::max(top, mags[static_cast<std::size_t>(k)]);
        const double floor = top * 1.0e-3; // bins 60 dB under the strongest don't count: noise would pull every colour to the middle
        double total = 0.0, weighted = 0.0;
        for (int k = k0; k <= k1; ++k)
            if (const double m = mags[static_cast<std::size_t>(k)]; m > floor)
            {
                total += m;
                weighted += m * position[static_cast<std::size_t>(k)];
            }
        if (total > 0.0)
            out[static_cast<std::size_t>(b)] = static_cast<std::uint8_t>(1 + std::lround(254.0 * std::clamp(weighted / total, 0.0, 1.0)));
    }
    return out;
}

std::array<std::uint8_t, 256> makeTone(const juce::AudioBuffer<float>& audio, double sampleRate)
{
    return makeTone(toMono(audio, audio.getNumSamples()), sampleRate);
}

// ---------------------------------------------------------------------------------------------------------------------
SampleInfo analyseSample(const juce::AudioBuffer<float>& audio, double sampleRate, const juce::String& fileName,
                         const juce::String& folders, const EmbeddedMetadata& meta, const AnalysisOptions& options)
{
    SampleInfo info;
    info.hints = parseHints(fileName, folders);
    info.sampleRate = sampleRate;
    info.channels = audio.getNumChannels();
    info.lengthSamples = audio.getNumSamples();
    info.durationSeconds = sampleRate > 0.0 ? audio.getNumSamples() / sampleRate : 0.0;
    if (sampleRate <= 0.0 || audio.getNumSamples() == 0 || audio.getNumChannels() == 0)
    {
        info.error = "empty or unreadable audio";
        return info;
    }

    const int n = std::min(audio.getNumSamples(), static_cast<int>(options.maxSeconds * sampleRate));
    juce::AudioBuffer<float> body(audio.getNumChannels(), n);
    for (int c = 0; c < audio.getNumChannels(); ++c)
        body.copyFrom(c, 0, audio, c, 0, n);
    for (int c = 0; c < body.getNumChannels(); ++c) // NaN / inf would poison every stage
    {
        auto* d = body.getWritePointer(c);
        for (int i = 0; i < n; ++i)
            if (! std::isfinite(d[i]))
                d[i] = 0.0f;
    }
    const auto mono = toMono(body, n);
    info.overview = makeOverview(mono);
    info.tone = makeTone(mono, sampleRate);
    if (body.getMagnitude(0, n) < 1.0e-5f)
    {
        info.type = SampleType::oneShot;
        info.error = "silent";
        info.ok = true;
        return info;
    }

    // Hits and percussiveness.
    const auto hits = nevo::audio::TransientDetector::detect(body, sampleRate, options.cancel);
    if (cancelled(options))
        return info;
    info.percussiveness = hits.percussiveness;
    for (double s : hits.onsets)
        info.onsetsSeconds.push_back(s / sampleRate);

    // Energy (raw, ranked later against the library).
    const auto energyFeatures = nevo::library::energy::measure(mono.data(), n, sampleRate);
    info.energyRaw = nevo::library::energy::rawScore(energyFeatures);

    // ---- Loop or one-shot -------------------------------------------------------------------------------------------
    const double duration = n / sampleRate;
    const bool metaTempo = meta.bpm > 0.0 && meta.beats > 0.0;
    double hintBpm = metaTempo ? meta.bpm : info.hints.bpm;
    if (meta.numerator == 3)
        info.beatsPerBar = 3;

    LoopTempo tempo;
    double beatOneSamples = 0.0;
    bool tempoTried = false;
    const bool clearlyShort = duration < 1.0;
    const bool saysOneShot = meta.oneShot || info.hints.type == SampleHints::Type::oneShot;
    if (! clearlyShort && ! saysOneShot)
    {
        tempoTried = true;
        const auto loopAudio = tiled(body, n, sampleRate, 8.0);
        double precise = 0.0;
        const double rough = nevo::audio::BpmDetector::estimateTempo(loopAudio, sampleRate, options.tempoRangeLow, &precise,
                                                                      &beatOneSamples, nevo::audio::BpmDetector::BeatOne::fromOnsets);
        if (cancelled(options))
            return info;
        const double detected = rough > 0.0 ? precise : 0.0;
        if (metaTempo)
        {
            tempo.bpm = meta.bpm;
            tempo.beats = meta.beats;
            tempo.wholeBars = std::fmod(meta.beats, info.beatsPerBar) < 1.0e-6;
            tempo.confidence = 0.98;
            tempo.source = meta.keyText.isNotEmpty() ? "apple loops" : "acid";
        }
        else
            tempo = loopTempoFromLength(loopAudio, sampleRate, duration, detected, hintBpm, options.tempoRangeLow, info.beatsPerBar);
    }

    const bool rhythmic = hits.onsets.size() >= 3 || info.percussiveness >= 0.3;
    if (metaTempo || meta.loop)
        info.type = SampleType::loop;
    else if (saysOneShot || clearlyShort)
        info.type = SampleType::oneShot;
    else if (tempo.bpm > 0.0 && tempo.wholeBars && (rhythmic || info.hints.type == SampleHints::Type::loop || info.hints.bars > 0))
        info.type = SampleType::loop;
    else if (info.hints.type == SampleHints::Type::loop && tempo.bpm > 0.0)
        info.type = SampleType::loop;
    else
        info.type = SampleType::oneShot;

    if (info.type == SampleType::loop && tempoTried && tempo.bpm > 0.0)
    {
        info.bpm = tempo.bpm;
        info.bpmConfidence = tempo.confidence;
        info.bars = tempo.beats / info.beatsPerBar;
        info.bpmSource = tempo.source;
        // A loop file starts on its bar: its tempo comes from its length in whole bars, and a DAW plays it from its
        // first sample. The beat finder's "beat one" (meant for whole tracks) can land on an off-beat hit or a pickup
        // and would shift the loop against the DAW's bar, so it is not used.
        (void) beatOneSamples;
        info.beatOneSeconds = 0.0;
    }

    // ---- Key, root, chord -------------------------------------------------------------------------------------------
    const auto key = readKey(mono, sampleRate, info.channels);
    if (cancelled(options))
        return info;
    const double kc = keyConfidence(key.summary);
    info.tuningCents = key.summary.tuningCents;

    if (info.type == SampleType::loop)
    {
        const bool drumLike = info.percussiveness >= 0.5 && kc < 0.55;
        info.kind = drumLike ? SampleKind::drums : SampleKind::tonal;
        if (! drumLike && key.summary.valid && key.summary.majorMinorKey >= 0)
        {
            info.key = key.summary.majorMinorKey;
            info.keyName = key.summary.displayName();
            info.camelot = rk::camelotCode(key.summary.displayCamelotKey());
            info.keyConfidence = kc;
            info.keySource = key.summary.mode.modal ? "mode stage"
                             : key.summary.majorMinorKey != key.summary.key ? "bass tonic"
                                                                            : "chroma";
        }
    }
    else
    {
        // One-shot: its root (or a chord), unless it is noise.
        const auto root = oneShotRoot(body, sampleRate);
        if (root.midi >= 0.0)
        {
            info.rootMidi = root.midi;
            info.rootConfidence = root.confidence;
            info.keySource = "YIN root";
        }
        else if (key.chord >= 0 && kc >= 0.4)
        {
            info.chord = key.chord;
            info.rootMidi = 48.0 + rk::chordRoot(key.chord);
            info.rootConfidence = kc;
            info.keyName = rk::chordName(key.chord);
            info.keySource = "chord";
        }
        else if (meta.rootNote >= 0)
        {
            info.rootMidi = meta.rootNote;
            info.rootConfidence = 0.6;
            info.keySource = "metadata";
        }
        // A long tonal one-shot (a pad, a chord) also gets a key.
        if (duration >= 2.0 && key.summary.valid && kc >= 0.6 && info.percussiveness < 0.4)
        {
            info.key = key.summary.majorMinorKey;
            info.camelot = rk::camelotCode(key.summary.displayCamelotKey());
            info.keyConfidence = kc;
            if (info.keyName.isEmpty())
                info.keyName = key.summary.displayName();
        }
    }

    // ---- Features, kind of one-shots --------------------------------------------------------------------------------
    info.features = makeFeatures(mono, sampleRate, info.percussiveness,
                                 hits.onsets.size() / std::max(0.25, duration), energyFeatures);
    if (info.type == SampleType::oneShot)
    {
        const float flatness = info.features[22];
        const bool noisy = flatness > 0.25f;
        if (noisy && info.chord < 0 && info.rootConfidence < 0.8)
        {
            info.rootMidi = -1.0; // a hat or a clap has no root worth pitching to
            info.rootConfidence = 0.0;
            info.keySource.clear();
        }
        const bool fxTagged = info.hints.tags.contains("FX") || info.hints.tags.contains("Riser") || info.hints.tags.contains("Impact")
                              || info.hints.tags.contains("Downlifter") || info.hints.tags.contains("Sweep");
        // The names say it first (a "Bass" hit is tonal however sharp its attack; a "Kick" is a drum however pitched),
        // then the sound: a clear, steady pitch is tonal, a sharp or noisy hit a drum.
        static const juce::StringArray drumTags { "Kick", "Snare", "Rim", "Clap", "Snap", "Hats", "Cymbal", "Ride", "Percussion",
                                                  "Shaker", "Tom", "Tops", "Fill", "Drums", "Break", "Foley" };
        static const juce::StringArray tonalTags { "Bass", "Sub", "Reese", "Synth", "Lead", "Pad", "Pluck", "Arp", "Stab", "Chords",
                                                   "Keys", "Piano", "Organ", "Guitar", "Strings", "Brass", "Woodwind", "Bells" };
        const auto tagged = [&info](const juce::StringArray& set) {
            for (const auto& t : info.hints.tags)
                if (set.contains(t))
                    return true;
            return false;
        };
        const bool pitched = info.rootMidi >= 0.0 && info.rootConfidence >= 0.6 && ! noisy;
        if (fxTagged || (duration > 2.5 && info.percussiveness < 0.2 && info.rootMidi < 0.0 && info.key < 0))
            info.kind = SampleKind::fx;
        else if (tagged(drumTags))
            info.kind = SampleKind::drums;
        else if (tagged(tonalTags) || pitched)
            info.kind = SampleKind::tonal;
        else if (info.percussiveness >= 0.5 || (noisy && info.rootMidi < 0.0))
            info.kind = SampleKind::drums;
        else
            info.kind = SampleKind::tonal;
    }

    // ---- The file name against the analysis -------------------------------------------------------------------------
    if (info.hints.bpm > 0.0 && info.bpm > 0.0 && ! octaveRelated(info.hints.bpm, info.bpm, 1.0 / info.bpm))
        info.bpmDisagrees = true;
    if (info.hints.key && info.hints.key->explicitMode && info.key >= 0)
    {
        const int hinted = rk::keyIndex(info.hints.key->tonic, info.hints.key->minor);
        const auto a = rk::toMusicalKey(hinted), b = rk::toMusicalKey(info.key);
        info.keyDisagrees = a.camelotNumber() != b.camelotNumber(); // a relative key is not a disagreement
    }

    info.ok = true;
    return info;
}
} // namespace nuvo::analysis
