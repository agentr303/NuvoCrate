#include <nuvo/analysis/SampleAnalyzer.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <numeric>

#include <nuvo/analysis/BpmDetector.h>
#include <nuvo/analysis/EnergyScore.h>
#include <nuvo/analysis/OneShotPitch.h>
#include <nuvo/analysis/TransientDetector.h>
#include <nuvo/analysis/rk/KeyAnalyzer.h>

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

// Major or minor, for a sample, on the engine's tonic. The engine (built for whole songs) leans major on a lone bass
// line, arp or pad: a note's 5th harmonic is two octaves and a major 3rd above it, so the tonic feeds the major 3rd and
// the 4th feeds the major 6th, and a minor loop with a quiet minor 3rd (or none) read as major. Here the minor side
// (m3 + m6) is weighed against the major side (M3 + M6) less that leakage, `leak` x (tonic + 4th).
// leak 0.3: on synthetic loops with known keys (progressions, arps, pads; sine to saw timbres; every key) every major
// stays major up to 0.3 and they start to fail at 0.4; minors read right 86 % -> 99 %. On 1,475 labelled minor loops
// from real sample packs, minor when the tonic is right: 35 % -> 93 %, exact key 16 % -> 42 %. (nuvocrate_cli
// --benchmark.) When the engine names a mode (Dorian, Phrygian...), its tonic is kept and the same rule picks major or
// minor: packs label samples major or minor, and on samples the mode stage was mostly wrong (a plain minor triad arp
// read as Phrygian; right on 1 of 4 real loops and 6 of 20 synthetic ones).
int sampleKey(const rk::KeySummary& s)
{
    if (! s.valid || s.majorMinorKey < 0)
        return s.majorMinorKey;
    constexpr double leak = 0.3;
    const int t = s.mode.modal && s.mode.tonic >= 0 ? s.mode.tonic : rk::keyTonic(s.majorMinorKey);
    const auto at = [&](int i) { return s.aggregate[static_cast<std::size_t>((t + i) % 12)]; };
    const bool minor = at(3) + at(8) >= at(4) + at(9) - leak * (at(0) + at(5));
    return rk::keyIndex(t, minor);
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

    // 1. The file name names a tempo at which the length is a whole number of bars (any number, 3 and 6 included, or
    //    the half-bar two-beat loop), within 2 % and a quarter of a beat: take it, whatever the beat finder heard. The
    //    name and the length are two readings that agree; the beat finder is the one that fails on a syncopated lead,
    //    a pad, a riser (it reads 3:4 or 4:5 of the tempo), and in a library a fifth of named loops were lost to it.
    if (hintBpm > 0.0)
    {
        const double beats = durationSeconds * hintBpm / 60.0;
        const double bars = std::round(beats / beatsPerBar);
        const double barBeats = bars >= 1.0 ? bars * beatsPerBar : 2.0;
        const double off = std::abs(beats - barBeats);
        if ((bars >= 1.0 || beatsPerBar == 4) && off <= std::min(0.02 * barBeats, 0.25))
        {
            out.bpm = barBeats * 60.0 / durationSeconds; // the length's own tempo: it loops without a gap
            out.beats = barBeats;
            out.wholeBars = bars >= 1.0;
            out.confidence = detected > 0.0 && octaveRelated(detected, out.bpm, 0.04) ? 0.97 : 0.9;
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
    }
    // 3. No whole-bar reading at all (a riser with a tail, a song-length stem): the name's tempo, as the name gives it.
    if (hintBpm > 0.0)
    {
        out.bpm = hintBpm;
        out.beats = durationSeconds * hintBpm / 60.0;
        out.wholeBars = false;
        out.confidence = 0.6;
        out.source = "file name";
        return out;
    }
    if (detected > 0.0)
    {
        const double folded = nevo::audio::BpmDetector::foldIntoRange(detected, rangeLow);
        out.bpm = folded;
        out.beats = durationSeconds * folded / 60.0;
        out.wholeBars = false;
        out.confidence = 0.4;
        out.source = "analysis";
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
    // An ACID or Apple Loops tempo is the file's own, unless it doesn't make the file's length (an ACID chunk left at
    // its 120 default on a 128 loop of 48 beats) and the name gives one that differs: then the name's is tried.
    const bool metaFits = meta.bpm > 0.0 && meta.beats > 0.0
                          && std::abs(meta.beats * 60.0 / meta.bpm - duration) <= 0.02 * duration;
    const bool metaTempo = meta.bpm > 0.0 && meta.beats > 0.0
                           && (metaFits || info.hints.bpm <= 0.0 || std::abs(std::log(info.hints.bpm / meta.bpm)) < 0.01);
    const double hintBpm = metaTempo ? meta.bpm : info.hints.bpm;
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

    // One hit, however sharp, is not a rhythm: a lone 808 or piano note of 1.5 s fits "1 bar at 160 BPM" exactly.
    const bool rhythmic = hits.onsets.size() >= 3 || (info.percussiveness >= 0.3 && hits.onsets.size() >= 2);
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
            info.key = sampleKey(key.summary);
            info.keyName = rk::keyLongName(info.key);
            info.camelot = rk::camelotCode(info.key);
            info.keyConfidence = kc;
            info.keySource = key.summary.mode.modal ? "mode stage"
                             : key.summary.majorMinorKey != key.summary.key ? "bass tonic"
                                                                            : "chroma";
        }
    }
    else
    {
        // One-shot: its pitch (OneShotPitch.h); else the note its name gives; else a chord, when the sound is periodic yet
        // no single note explains it (a chord found in noise is not one); else the file's metadata.
        const auto pitch = trackOneShotPitch(body, sampleRate);
        const int namePc = options.useNameKey && info.hints.key ? info.hints.key->tonic : -1;
        const bool chordHeard = key.chord >= 0 && kc >= 0.4 && (pitch.polyphonic || (pitch.candidate >= 0.0 && pitch.harmonicity < 0.7));
        // A pitch class in the octave nearest `around`.
        const auto inOctave = [](int pc, double around) {
            const int base = static_cast<int>(std::lround(around));
            for (int d = 0; d <= 6; ++d)
                for (int s : { d, -d })
                    if ((((base + s) % 12) + 12) % 12 == pc)
                        return static_cast<double>(base + s);
            return around;
        };
        const auto pcOf = [](double midi) { return ((static_cast<int>(std::lround(midi)) % 12) + 12) % 12; };
        if (pitch.lower >= 0.0)
        {
            // Two notes: the one the name gives, when it gives one of them (labels of a fourth name either); else the
            // root its interval implies (OneShotPitch.h).
            info.lowerMidi = pitch.lower;
            info.upperMidi = pitch.upper;
            if (namePc >= 0 && (namePc == pcOf(pitch.lower) || namePc == pcOf(pitch.upper)))
            {
                info.rootMidi = namePc == pcOf(pitch.lower) ? pitch.lower : pitch.upper;
                info.rootConfidence = 0.85;
                info.keySource = "two notes, file name";
            }
            else
            {
                info.rootMidi = pitch.midi;
                info.rootConfidence = pitch.confidence;
                info.keySource = "two notes";
            }
        }
        else if (pitch.midi >= 0.0 && pitch.confidence >= 0.6)
        {
            info.rootMidi = pitch.midi;
            info.rootConfidence = pitch.confidence;
            info.keySource = "pitch";
        }
        else if (namePc >= 0)
        {
            const double around = pitch.midi >= 0.0       ? pitch.midi
                                  : pitch.candidate >= 0.0 ? pitch.candidate
                                  : chordHeard             ? 48.0 + rk::chordRoot(key.chord)
                                                           : 48.0;
            info.rootMidi = inOctave(namePc, around);
            info.rootConfidence = 0.8;
            info.keySource = "file name";
        }
        else if (pitch.midi >= 0.0 && ! (pitch.polyphonic && chordHeard))
        {
            info.rootMidi = pitch.midi; // a reading to go by, marked as uncertain
            info.rootConfidence = pitch.confidence;
            info.keySource = "pitch";
        }
        else if (chordHeard)
        {
            // The chord stage knows triads: a minor 7th is read as the major triad on its 3rd (Cm7, C Eb G Bb, as Eb).
            // A bass a minor 3rd under a major triad, and not in it, names it: the minor 7th on the bass. (The same
            // reading of a minor triad over a bass a major 3rd down as a major 7th, or over a minor 3rd as a m7b5, lost
            // more of the library's labelled roots than it found, and is not made.)
            int chord = key.chord;
            juce::String name = rk::chordName(chord);
            if (pitch.lowest >= 0.0 && rk::chordQuality(chord) == rk::ChordQuality::major)
            {
                const int bass = pcOf(pitch.lowest);
                if ((rk::chordRoot(chord) - bass + 12) % 12 == 3)
                {
                    chord = rk::chordIndex(bass, rk::ChordQuality::minor);
                    name = rk::noteName(bass) + "m7";
                }
            }
            const int root = rk::chordRoot(chord);
            info.chord = chord;
            info.rootMidi = pitch.lowest >= 0.0 ? std::round(pitch.lowest) + (root - pcOf(pitch.lowest) + 12) % 12 : 48.0 + root;
            // Sure only when the chord's root is also the period its notes share (a major triad's root, two octaves
            // down): the chord stage alone names the wrong root of a stab two times in three. A bass on the root is
            // no such check: pads and stabs often stand on their fifth, and their labels name the key.
            const bool periodAgrees = pitch.candidate >= 0.0 && pcOf(pitch.candidate) == root;
            info.rootConfidence = periodAgrees ? kc : std::min(kc, 0.45);
            info.keyName = name;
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
            info.key = sampleKey(key.summary);
            info.camelot = rk::camelotCode(info.key);
            info.keyConfidence = kc;
            if (info.keyName.isEmpty())
                info.keyName = rk::keyLongName(info.key);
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
                                                  "Shaker", "Tom", "Tops", "Fill", "Drums", "Break", "Foley", "Field Recording" };
        static const juce::StringArray tonalTags { "Bass", "Sub", "Reese", "Synth", "Lead", "Pad", "Pluck", "Arp", "Stab", "Chords",
                                                   "Keys", "Piano", "Organ", "Guitar", "Strings", "Brass", "Woodwind", "Bells",
                                                   "Mallets", "Kalimba", "Mandolin", "Sitar", "Harp", "Melody", "Sequence" };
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
    if (info.type == SampleType::oneShot && (info.keySource == "pitch" || info.keySource.startsWith("two notes")))
    {
        const auto pcOf = [](double midi) { return ((static_cast<int>(std::lround(midi)) % 12) + 12) % 12; };
        const bool two = info.keySource.startsWith("two notes");
        info.tuningCents = 100.0 * (two ? info.lowerMidi - std::round(info.lowerMidi) : info.rootMidi - std::round(info.rootMidi));
        // A note the audio is sure of, and the name gives another: a bare "C" names the note. A key ("Cm", "E major")
        // names the song's key, and a note of its tonic chord (a "Cm" vocal sung on G) fits it. Two notes: the name
        // may give either.
        if (info.hints.key && info.rootConfidence >= 0.6)
        {
            const int tonic = info.hints.key->tonic;
            const auto named = [&](int pc) {
                const int above = (pc - tonic + 12) % 12;
                // A drum's pitch is a sweep's end, and its label a rounding of somewhere along it: a semitone off is
                // the label's looseness, not a disagreement (the inspector still shows both).
                if (above == 0 || (info.kind == SampleKind::drums && (above == 1 || above == 11)))
                    return true;
                return info.hints.key->explicitMode && (above == 7 || above == (info.hints.key->minor ? 3 : 4));
            };
            info.keyDisagrees = two ? ! named(pcOf(info.lowerMidi)) && ! named(pcOf(info.upperMidi)) : ! named(pcOf(info.rootMidi));
        }
    }
    if (info.hints.bpm > 0.0 && info.bpm > 0.0 && ! octaveRelated(info.hints.bpm, info.bpm, 1.0 / info.bpm))
        info.bpmDisagrees = true;
    if (info.hints.key && info.hints.key->explicitMode)
    {
        const int hinted = rk::keyIndex(info.hints.key->tonic, info.hints.key->minor);
        if (options.useNameKey)
        {
            // The name's key is the key (on a one-shot too: its root stays as read). Nothing left to disagree with.
            info.key = hinted;
            info.keyName = rk::keyLongName(hinted);
            info.camelot = rk::camelotCode(hinted);
            info.keyConfidence = 1.0;
            info.keySource = "file name";
        }
        else if (info.key >= 0)
        {
            const auto a = rk::toMusicalKey(hinted), b = rk::toMusicalKey(info.key);
            info.keyDisagrees = info.keyDisagrees || a.camelotNumber() != b.camelotNumber(); // a relative key is not a disagreement
        }
    }

    info.ok = true;
    return info;
}
} // namespace nuvo::analysis
