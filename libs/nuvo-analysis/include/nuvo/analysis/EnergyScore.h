#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include <juce_core/juce_core.h>

namespace nevo::library
{
// A track's energy (LIBRARY_CURATION_PLAN.md L0, owner decision 2026-10-08): how driving it feels, not how loud it
// was mastered. Pure; the importer runs it on the analysis worker over the track's first five minutes (mono).
//
// Four features, each a ratio, so the same track 6 dB quieter scores the same:
//  - sustain: the mean short-term (50 ms) level over the loud end of the track's own levels (busy music keeps it up);
//  - onsets: hits a second (a 50 ms window well above the ones before it), 8 a second = all the way;
//  - low end: the share of energy under ~150 Hz (kick and bass);
//  - brightness: the share above ~4 kHz (hats, noise, leads).
// raw = 0.30 sustain + 0.35 onsets + 0.15 low + 0.20 brightness, 0..1 (0: no sound). The library shows it as a level
// 1-10 against the other tracks (energyLevel).
namespace energy
{
struct Features
{
    double sustain = 0.0, onsetsPerSecond = 0.0, lowShare = 0.0, brightShare = 0.0;
};

[[nodiscard]] inline Features measure(const float* mono, int numSamples, double sampleRate)
{
    Features f;
    if (mono == nullptr || numSamples <= 0 || sampleRate <= 0.0)
        return f;

    // Band shares: one-pole low-pass at 150 Hz, and what is left above a 4 kHz low-pass.
    const double lowCoeff = 1.0 - std::exp(-2.0 * juce::MathConstants<double>::pi * 150.0 / sampleRate);
    const double highCoeff = 1.0 - std::exp(-2.0 * juce::MathConstants<double>::pi * 4000.0 / sampleRate);
    double low = 0.0, below4k = 0.0, lowEnergy = 0.0, brightEnergy = 0.0, total = 0.0;

    const int window = std::max(1, static_cast<int>(sampleRate * 0.05));
    std::vector<double> levels;
    levels.reserve(static_cast<std::size_t>(numSamples / window + 1));
    double windowSum = 0.0;
    int inWindow = 0;
    for (int i = 0; i < numSamples; ++i)
    {
        const double x = mono[i];
        low += lowCoeff * (x - low);
        below4k += highCoeff * (x - below4k);
        const double high = x - below4k;
        lowEnergy += low * low;
        brightEnergy += high * high;
        total += x * x;
        windowSum += x * x;
        if (++inWindow == window)
        {
            levels.push_back(std::sqrt(windowSum / window));
            windowSum = 0.0;
            inWindow = 0;
        }
    }
    if (total <= 0.0 || levels.empty())
        return f;
    f.lowShare = lowEnergy / total;
    f.brightShare = brightEnergy / total;

    auto sorted = levels;
    std::sort(sorted.begin(), sorted.end());
    const double loud = sorted[static_cast<std::size_t>(0.95 * static_cast<double>(sorted.size() - 1))];
    if (loud <= 0.0)
        return f;
    // Sustain: over the windows that sound (above -40 dB of the loud level: silence and fades do not count).
    double sum = 0.0;
    int counted = 0;
    for (const double level : levels)
        if (level > loud * 0.01)
        {
            sum += std::min(level, loud);
            ++counted;
        }
    f.sustain = counted > 0 ? sum / counted / loud : 0.0;

    // Onsets: a window at least 1.6x the mean of the four before it, and at least a fifth of the loud level.
    int onsets = 0;
    for (std::size_t i = 4; i < levels.size(); ++i)
    {
        const double before = (levels[i - 1] + levels[i - 2] + levels[i - 3] + levels[i - 4]) / 4.0;
        if (levels[i] > loud * 0.2 && levels[i] > before * 1.6)
            ++onsets;
    }
    f.onsetsPerSecond = onsets / (static_cast<double>(numSamples) / sampleRate);
    return f;
}

[[nodiscard]] inline double rawScore(const Features& f)
{
    if (f.sustain <= 0.0)
        return 0.0;
    const double score = 0.30 * juce::jlimit(0.0, 1.0, f.sustain)
                       + 0.35 * juce::jlimit(0.0, 1.0, f.onsetsPerSecond / 8.0)
                       + 0.15 * juce::jlimit(0.0, 1.0, f.lowShare / 0.6)
                       + 0.20 * juce::jlimit(0.0, 1.0, f.brightShare / 0.12);
    return juce::jlimit(0.001, 1.0, score); // > 0: measured
}

[[nodiscard]] inline double rawScore(const float* mono, int numSamples, double sampleRate)
{
    return rawScore(measure(mono, numSamples, sampleRate));
}

// The level a library shows (1-10; 0 = not measured): where the track sits among `sortedRaws` (every measured
// track's raw score, sorted), so a library of techno still spans the scale. Fewer than 20 measured tracks: the raw
// score itself (1 + 9 raw), as a percentile of a handful means little.
inline constexpr int minTracksForPercentile = 20;
[[nodiscard]] inline int level(double raw, const std::vector<double>& sortedRaws)
{
    if (raw <= 0.0)
        return 0;
    if (static_cast<int>(sortedRaws.size()) < minTracksForPercentile)
        return juce::jlimit(1, 10, 1 + static_cast<int>(std::lround(raw * 9.0)));
    const auto lower = std::lower_bound(sortedRaws.begin(), sortedRaws.end(), raw);
    const auto upper = std::upper_bound(sortedRaws.begin(), sortedRaws.end(), raw);
    const double below = static_cast<double>(lower - sortedRaws.begin());
    const double equal = static_cast<double>(upper - lower);
    const double percentile = (below + 0.5 * equal) / static_cast<double>(sortedRaws.size());
    return juce::jlimit(1, 10, 1 + static_cast<int>(percentile * 10.0));
}
} // namespace energy
} // namespace nevo::library
