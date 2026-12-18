#pragma once

#include <algorithm>
#include <utility>
#include <atomic>
#include <cmath>
#include <iterator>
#include <limits>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "TransientDetector.h"
#include "WarpMap.h"

namespace nevo::audio
{
class BpmDetector
{
public:
    static constexpr double minDetectableBpm = 60.0;
    static constexpr double maxDetectableBpm = 200.0;

    // The tempo range (Bible §6), one octave wide: [low, 2 x low]. Every detected tempo is folded into
    // it, so each tempo has exactly one reading (a range wider than an octave, such as 78-180, holds
    // both 87 and 174 and would have to guess). The user picks it in Settings > Library; the app sets
    // it here at start and on every change, and the deck and the importer both read it.
    static constexpr double defaultRangeLow = 88.0; // 88-176 BPM
    static void setTempoRangeLow(double low) { rangeLowStorage().store(std::clamp(low, 40.0, 200.0)); }
    [[nodiscard]] static double getTempoRangeLow() { return rangeLowStorage().load(); }
    [[nodiscard]] static double foldIntoRange(double bpm, double low)
    {
        constexpr double slack = 0.5; // the boundary tempo itself stays (176 in 88-176)
        if (bpm <= 0.0)
            return 0.0;
        while (bpm < low - 1.0e-9)
            bpm *= 2.0;
        while (bpm > 2.0 * low + slack)
            bpm *= 0.5;
        return bpm;
    }

    // The rough tempo (Bible §6), folded into the tempo range [low, 2 x low] (default: the app's).
    //  1. Onset envelope: positive rise of the RMS over ~12 ms windows every ~3 ms, over at most the
    //     first analysisSeconds after the first sound.
    //  2. Every tempo from 60 to 200 BPM in 0.1 steps is scored by the envelope's autocorrelation at
    //     1, 2 and 4 beats (weights 1, 1/2, 1/4), with fractional lags (linear interpolation), so the
    //     frame size never rounds the tempo.
    //  3. The local maxima are folded into the range; maxima that land on the same tempo (octaves)
    //     count once, with their best score. The strongest wins; the next ones are `rivals`, for
    //     estimateTempo's whole-track comb to decide between (a 3:2 pair such as 116 / 174 scores
    //     alike here, but not in the comb).
    // Returns 0 for silence or less than 2 s of audio.
    static double detect(const juce::AudioBuffer<float>& buffer, double sampleRate)
    {
        return detect(buffer, sampleRate, getTempoRangeLow(), nullptr);
    }

    static double detect(const juce::AudioBuffer<float>& buffer, double sampleRate, double rangeLow,
                         std::vector<double>* rivals)
    {
        const auto envelope = onsetEnvelope(buffer, sampleRate);
        if (envelope.values.empty())
            return 0.0;

        const auto& env = envelope.values;
        const double framesPerMinute = 60.0 / envelope.hopSeconds;
        const auto lagFor = [framesPerMinute](double bpm) { return framesPerMinute / bpm; };
        const auto score = [&env, &lagFor](double bpm)
        {
            const double lag = lagFor(bpm);
            return autocorrelateFractional(env, lag) + 0.5 * autocorrelateFractional(env, 2.0 * lag)
                 + 0.25 * autocorrelateFractional(env, 4.0 * lag);
        };

        const int steps = static_cast<int>((maxDetectableBpm - minDetectableBpm) * 10.0);
        std::vector<double> scores(static_cast<std::size_t>(steps + 1), 0.0);
        for (int step = 0; step <= steps; ++step)
        {
            const double bpm = minDetectableBpm + step * 0.1;
            if (lagFor(bpm) * 4.0 < static_cast<double>(env.size()) - 2.0) // needs four beats of envelope
                scores[static_cast<std::size_t>(step)] = score(bpm);
        }

        // Local maxima, folded, merged when they land within 0.5 BPM of each other.
        std::vector<std::pair<double, double>> candidates; // score, folded bpm
        for (int step = 1; step < steps; ++step)
        {
            const double value = scores[static_cast<std::size_t>(step)];
            if (value <= 0.0 || value < scores[static_cast<std::size_t>(step - 1)] || value <= scores[static_cast<std::size_t>(step + 1)])
                continue;
            const double folded = foldIntoRange(minDetectableBpm + step * 0.1, rangeLow);
            bool merged = false;
            for (auto& candidate : candidates)
                if (std::abs(candidate.second - folded) < 0.5)
                {
                    candidate.first = std::max(candidate.first, value);
                    merged = true;
                }
            if (! merged)
                candidates.push_back({ value, folded });
        }
        if (candidates.empty())
            return 0.0;
        std::sort(candidates.begin(), candidates.end(), [](const auto& x, const auto& y) { return x.first > y.first; });

        if (rivals != nullptr)
            for (std::size_t i = 1; i < candidates.size() && rivals->size() < 4; ++i)
                rivals->push_back(candidates[i].second);
        return candidates.front().second;
    }

    // First sample whose magnitude exceeds 1% of the buffer peak, refined to the local
    // maximum within +/-32 samples. Sub-millisecond, unlike findFirstOnsetSample's
    // 256-sample blocks. Returns 0 for silence.
    static double findFirstTransientSample(const juce::AudioBuffer<float>& buffer, double /*sampleRate*/)
    {
        const int numSamples = buffer.getNumSamples();
        const int numChannels = buffer.getNumChannels();

        if (numSamples <= 0 || numChannels <= 0)
            return 0.0;

        float peak = 0.0f;
        for (int channel = 0; channel < numChannels; ++channel)
            peak = std::max(peak, buffer.getMagnitude(channel, 0, numSamples));

        if (peak <= 0.0f)
            return 0.0;

        const float threshold = 0.01f * peak;
        int first = -1;

        for (int i = 0; i < numSamples && first < 0; ++i)
            if (maxAbsAcrossChannels(buffer, i) > threshold)
                first = i;

        if (first < 0)
            return 0.0;

        constexpr int refineRadius = 32;
        const int start = std::max(0, first - refineRadius);
        const int end = std::min(numSamples - 1, first + refineRadius);
        int best = first;
        float bestValue = maxAbsAcrossChannels(buffer, first);

        for (int i = start; i <= end; ++i)
        {
            const float value = maxAbsAcrossChannels(buffer, i);
            if (value > bestValue)
            {
                bestValue = value;
                best = i;
            }
        }

        return static_cast<double>(best);
    }

    // How well a beat grid at `bpm` fits the whole track: the onset envelope summed at every beat
    // position (best phase), per beat. Sharp around the true tempo on a long track, since a small
    // tempo error drifts the later beats away from the hits.
    static double combScore(const juce::AudioBuffer<float>& buffer, double sampleRate, double bpm)
    {
        const auto envelope = onsetEnvelope(buffer, sampleRate, 1.0e9);
        return envelope.values.empty() ? 0.0 : combOverEnvelope(envelope, sampleRate, bpm, nullptr);
    }

    // How beat 1 is placed: fromOnsets (the importer, the tests) finds the track's onsets (TransientDetector) and moves
    // beat 1 by their median offset (refineBeatOne); combOnly leaves that to the caller (the deck: its onsets are a
    // second job after the track is playable, DECK_TEMPO_PLAN.md DT1, which then refines beat 1).
    enum class BeatOne { fromOnsets, combOnly };

    // The whole tempo pipeline shared by the deck and the importer (Bible §6). Returns detect()'s
    // rough tempo; writes the precise tempo and the sample of beat 1.
    //  - Tempo: the comb score (every beat of the whole track, best phase) around the rough tempo,
    //    +/-1.5 BPM in 0.02 steps, then +/-0.03 in 0.002 steps and a parabola through the peak. On a
    //    real mix this peaks sharply at the true tempo; a least-squares fit of onsets did not (bass and
    //    percussion onsets biased it by 0.1-0.2%).
    //  - Beat 1: the comb's phase (kick-checked); beat 1 is the grid beat nearest the first audible block (a soft intro
    //    still counts). With BeatOne::fromOnsets, then corrected to the sample by refineBeatOne.
    // Both outputs stay untouched when no tempo is found (silence, less than 2 s).
    static double estimateTempo(const juce::AudioBuffer<float>& buffer, double sampleRate,
                                double* bpmOut, double* beatOneOut, BeatOne mode = BeatOne::fromOnsets)
    {
        return estimateTempo(buffer, sampleRate, getTempoRangeLow(), bpmOut, beatOneOut, mode);
    }

    // Beat 1 to the sample: moved by the median offset of the onsets within 5% of a beat of the grid through `beatOne`
    // at `bpm` (unchanged without such onsets). The correction is under 5% of a beat, so it never changes which beat
    // is beat 1.
    static double refineBeatOne(const std::vector<double>& onsets, double bpm, double sampleRate, double beatOne)
    {
        if (bpm <= 0.0 || sampleRate <= 0.0)
            return beatOne;
        const double beatSamples = 60.0 / bpm * sampleRate;
        std::vector<double> residuals;
        for (const double onset : onsets)
        {
            const double residual = onset - (beatOne + std::round((onset - beatOne) / beatSamples) * beatSamples);
            if (std::abs(residual) <= 0.05 * beatSamples)
                residuals.push_back(residual);
        }
        if (residuals.empty())
            return beatOne;
        std::nth_element(residuals.begin(), residuals.begin() + static_cast<std::ptrdiff_t>(residuals.size() / 2), residuals.end());
        return beatOne + residuals[residuals.size() / 2];
    }

    static double estimateTempo(const juce::AudioBuffer<float>& buffer, double sampleRate, double rangeLow,
                                double* bpmOut, double* beatOneOut, BeatOne mode = BeatOne::fromOnsets)
    {
        std::vector<double> rivals;
        const double detected = detect(buffer, sampleRate, rangeLow, &rivals);
        if (detected <= 0.0)
            return 0.0;

        double bpm = detected;
        double beatOne = firstLoudSample(buffer);
        const auto envelope = onsetEnvelope(buffer, sampleRate, 1.0e9);

        if (! envelope.values.empty())
        {
            const auto comb = [&envelope, sampleRate](double t) { return combOverEnvelope(envelope, sampleRate, t, nullptr); };

            // The rough stage can pick a tempo in a simple ratio to the true one (3/2 in drum and bass,
            // 2/3 or 4/3 in hip-hop...) when its scores are close. The comb over the whole track decides:
            // the best of the winner and its rivals, each at its own comb peak within +/-0.5 BPM. (Measured
            // on real drum and bass: the true tempo's comb beat its 3:2 relative by 1.02-1.33x, the other
            // way 0.64-0.89x.) The peak is sharp on a long track (half its height within ~0.02 BPM), so it
            // is searched in 0.01 steps and then 0.002: a coarser grid can miss the true tempo's peak but
            // hit a rival's, and pick the rival. Each candidate is judged with its half tempo too (every
            // other beat): a real tempo's beats pair up (kick and snare), a false one's drift apart, so the
            // half-tempo comb separates an 8:7 or 4:3 look-alike the plain comb scores alike (hip-hop: 99.1
            // against 86.7 BPM, 0.40 against 0.32, where the plain comb had 0.146 against 0.156).
            const auto judged = [&comb](const std::pair<double, double>& peak)
            {
                return peak.second + comb(0.5 * peak.first);
            };
            const auto peakNear = [&comb](double around)
            {
                double at = around, score = 0.0;
                for (double t = around - 0.5; t <= around + 0.5 + 1.0e-9; t += 0.01)
                    if (const double v = comb(t); v > score)
                    {
                        score = v;
                        at = t;
                    }
                const double coarse = at;
                for (double t = coarse - 0.01; t <= coarse + 0.01 + 1.0e-9; t += 0.002)
                    if (const double v = comb(t); v > score)
                    {
                        score = v;
                        at = t;
                    }
                return std::pair<double, double> { at, score };
            };
            const auto winner = peakNear(detected);
            double centre = winner.first, centreScore = judged(winner);
            for (const double rival : rivals)
            {
                const auto peak = peakNear(rival);
                if (const double score = judged(peak); score > centreScore)
                {
                    centre = peak.first;
                    centreScore = score;
                }
            }

            double best = centre, bestScore = comb(centre);
            for (double t = centre - 1.5; t <= centre + 1.5 + 1.0e-9; t += 0.02)
                if (const double v = comb(t); v > bestScore)
                {
                    bestScore = v;
                    best = t;
                }

            constexpr double fine = 0.002;
            const double peak = best;
            for (double t = peak - 0.03; t <= peak + 0.03 + 1.0e-9; t += fine)
                if (const double v = comb(t); v > bestScore)
                {
                    bestScore = v;
                    best = t;
                }

            // Parabola through the peak and its neighbours. Its vertex lies within a step of the peak; a nearly flat
            // comb (tiny curvature) once threw it to a negative tempo, and the kick check below then read memory
            // before the audio.
            const double left = comb(best - fine), right = comb(best + fine);
            const double curvature = left - 2.0 * bestScore + right;
            if (curvature < 0.0 && std::isfinite(curvature))
                best += juce::jlimit(-fine, fine, 0.5 * fine * (left - right) / curvature);
            bpm = std::isfinite(best) && best > 0.0 ? best : peak;

            double phase = 0.0;
            combOverEnvelope(envelope, sampleRate, bpm, &phase);
            const double beatSamples = 60.0 / bpm * sampleRate;

            // Kick, not off-beat: an open hat, clap or bass stab on the off-beat can have a sharper
            // attack than the kick, putting the comb's best phase half a beat off. The kick owns the
            // lowest band, so compare the two phases with an envelope of the audio below 120 Hz.
            const double lowOffset = kickPhaseCorrection(buffer, sampleRate, bpm, phase);
            phase += lowOffset;

            // Beat 1: the comb's beat nearest the first audible block (the first block reaching -30 dBFS: a soft intro
            // still counts, where the onsets might miss it), then to the sample from the onsets.
            beatOne = phase + std::round((beatOne - phase) / beatSamples) * beatSamples;
            if (mode == BeatOne::fromOnsets)
                beatOne = refineBeatOne(TransientDetector::detect(buffer, sampleRate).onsets, bpm, sampleRate, beatOne);
        }

        if (bpmOut != nullptr)
            *bpmOut = bpm;
        if (beatOneOut != nullptr)
            *beatOneOut = beatOne;
        return detected;
    }

    // First and last sample (inclusive) above -60 dBFS on any channel; both 0 for silence.
    static void findFirstAndLastSound(const juce::AudioBuffer<float>& buffer, double /*sampleRate*/,
                                      double& firstSound, double& lastSound)
    {
        firstSound = 0.0;
        lastSound = 0.0;

        constexpr float silenceThreshold = 0.001f; // -60 dBFS
        const int numSamples = buffer.getNumSamples();
        int first = -1;
        int last = -1;

        for (int i = 0; i < numSamples; ++i)
        {
            if (maxAbsAcrossChannels(buffer, i) > silenceThreshold)
            {
                if (first < 0)
                    first = i;
                last = i;
            }
        }

        if (first >= 0)
        {
            firstSound = static_cast<double>(first);
            lastSound = static_cast<double>(last);
        }
    }

    // ---- Tempo following (DECK_TEMPO_PLAN.md DT3) ----
    // A track whose tempo moves (a live drummer, an old record, a ramp) gets a grid that follows it: sparse WarpMap
    // markers, one every 4 bars, every bar only where the tempo bends (never one per beat: in SYNC a per-beat tempo is a
    // per-beat pitch flutter). A steady track, or one without the rhythm to tell, keeps its straight grid.
    struct TempoFollow
    {
        std::vector<WarpMap::Marker> markers; // beats from beat 1, file seconds; empty: keep the straight grid
        bool steady = true;
        int windows = 0, confident = 0;       // the steadiness check's 16-bar windows, and those with a clear beat
        double worstOffsetMs = 0.0;           // its largest phase error against the straight grid
        double bpm = 0.0;                     // the tempo it judged steadiness at (the comb's peak over the whole track)
        std::vector<double> beats;            // the tracked beats (file samples, to the sample), when it followed
        std::vector<double> windowMs;         // each window's phase against the median (NaN: no clear beat); diagnostics
    };

    static constexpr int followWindowBeats = 64;   // 16 bars
    static constexpr int followHopBeats = 16;      // 4 bars
    static constexpr double steadyMs = 10.0;       // a window's phase error that still counts as the one tempo
    static constexpr double plateauMs = 2.0;       // neighbouring windows this close hold one offset: a sound, not a tempo
    static constexpr double followReach = 0.08;    // the local tempo stays within 8 % of the track's (no octave jumps)
    static constexpr double bendPerSegment = 0.005; // a 4-bar segment whose tempo moves this much gets a marker per bar

    // `bpm` and `beatOne` (a sample) are the straight grid estimateTempo found; `onsets` (TransientDetector's, file
    // samples) place the tracked beats to the sample. Off the audio thread: it allocates, about one pass of the onset
    // envelope plus, for a moving tempo only, the local comb and the beat tracker. `cancel` stops it (empty result).
    static TempoFollow followTempo(const juce::AudioBuffer<float>& buffer, double sampleRate, double bpmIn, double beatOne,
                                   const std::vector<double>& onsets, const std::atomic<bool>* cancel = nullptr)
    {
        TempoFollow result;
        result.bpm = bpmIn;
        const auto cancelled = [cancel] { return cancel != nullptr && cancel->load(std::memory_order_relaxed); };
        if (bpmIn <= 0.0 || sampleRate <= 0.0)
            return result;
        const auto envelope = onsetEnvelope(buffer, sampleRate, 1.0e9);
        if (envelope.values.empty() || cancelled())
            return result;

        // The tempo to the comb's peak over this whole envelope (+-0.3 %). The deck's estimateTempo already is that peak
        // (nothing moves); the importer's comes from the first minute, and a 0.05 % error there is a 100 ms drift over
        // five minutes, which the steadiness check would take for a moving tempo.
        double bpm = bpmIn;
        {
            double bestScore = combOverEnvelope(envelope, sampleRate, bpm, nullptr);
            const double coarse = bpmIn;
            for (double t = coarse * 0.997; t <= coarse * 1.003 + 1.0e-9; t += coarse * 0.0001)
                if (const double v = combOverEnvelope(envelope, sampleRate, t, nullptr); v > bestScore)
                {
                    bestScore = v;
                    bpm = t;
                }
            const double peak = bpm;
            for (double t = peak - coarse * 0.0001; t <= peak + coarse * 0.0001 + 1.0e-9; t += coarse * 0.00001)
                if (const double v = combOverEnvelope(envelope, sampleRate, t, nullptr); v > bestScore)
                {
                    bestScore = v;
                    bpm = t;
                }
            result.bpm = bpm;
        }
        if (cancelled())
            return result;

        const auto& env = envelope.values;
        const double hop = envelope.hopSeconds * sampleRate; // samples per envelope frame
        const double beatSamples = 60.0 / bpm * sampleRate;
        const double endSample = envelope.startSample + static_cast<double>(env.size() - 1) * hop;
        const auto frameOf = [&envelope, hop](double sample) { return (sample - envelope.startSample) / hop; };

        // (1) Is it steady? Each 16-bar window (hop 4 bars) finds its own beat phase against the straight grid, within an
        // eighth of a beat (so a 16th hat or an off-beat never counts), measured from the track's median phase. From the
        // onsets when there are any: the median distance of the window's on-beat attacks from the grid (at least 12 of
        // them, closely grouped). Not from the onset envelope: its peak lags each attack by however long that sound takes
        // to rise, so on steady studio tracks its phase jumped between levels (+25, +41, -18 ms) section by section as
        // the kick, a clap or the bass led (2026-10-30, the owner's progressive folders); attacks don't. The envelope is
        // the fallback without onsets. Unclear windows (breakdowns) don't count. Each clear window is aligned (within
        // steadyMs), on a plateau (level with a neighbour within plateauMs, off the search's edge: a different sound,
        // not a tempo) or drifting. A tempo that moves drifts window after window (a few ms each, or off the edge):
        // unsteady when two drifting windows come in a row, or more than a quarter of the clear ones.
        // The comb over part of the envelope at one tempo: its best phase's energy per beat.
        const auto combIn = [&env, hop, sampleRate, &frameOf](double from, double to, double tempo)
        {
            const double beatFrames = 60.0 / tempo * sampleRate / hop;
            const double first = std::max(0.0, frameOf(from)), last = std::min(static_cast<double>(env.size() - 2), frameOf(to));
            double best = 0.0;
            for (double phase = 0.0; phase < beatFrames; phase += 1.0)
            {
                double energy = 0.0;
                int count = 0;
                for (double frame = first + phase; frame < last; frame += beatFrames, ++count)
                    energy += sampleEnvelope(env, frame);
                if (count > 0)
                    best = std::max(best, energy / count);
            }
            return best;
        };
        std::vector<double> offsets;
        std::vector<bool> atEdge, mismatch; // mismatch: no clear beat at the track's tempo, a clear one at another
        const double windowSamples = followWindowBeats * beatSamples, hopSamples = followHopBeats * beatSamples;
        std::vector<double> residuals;
        for (double from = envelope.startSample; from + windowSamples <= endSample; from += hopSamples)
        {
            ++result.windows;
            const double firstBeat = std::ceil((from - beatOne) / beatSamples);
            const double beatFrames = beatSamples / hop;
            double bestShift = 0.0; // frames
            bool clear = false;
            if (! onsets.empty())
            {
                residuals.clear();
                for (auto it = std::lower_bound(onsets.begin(), onsets.end(), from); it != onsets.end() && *it < from + windowSamples; ++it)
                {
                    const double r = *it - (beatOne + std::round((*it - beatOne) / beatSamples) * beatSamples);
                    if (std::abs(r) <= 0.125 * beatSamples)
                        residuals.push_back(r);
                }
                if (residuals.size() >= 12)
                {
                    const auto middle = residuals.begin() + static_cast<std::ptrdiff_t>(residuals.size() / 2);
                    std::nth_element(residuals.begin(), middle, residuals.end());
                    const double median = *middle;
                    for (auto& r : residuals)
                        r = std::abs(r - median);
                    std::nth_element(residuals.begin(), middle, residuals.end());
                    clear = *middle <= 0.015 * sampleRate; // grouped: the attacks agree on a phase
                    bestShift = median / hop;
                }
            }
            else
            {
                double best = -1.0, sum = 0.0;
                int shifts = 0;
                for (double shift = -0.125 * beatFrames; shift <= 0.125 * beatFrames; shift += 0.25, ++shifts)
                {
                    double energy = 0.0;
                    for (int k = 0; k < followWindowBeats; ++k)
                        energy += sampleEnvelope(env, frameOf(beatOne + (firstBeat + k) * beatSamples) + shift);
                    sum += energy;
                    if (energy > best)
                    {
                        best = energy;
                        bestShift = shift;
                    }
                }
                const double mean = shifts > 0 ? sum / shifts : 0.0;
                clear = best > 0.0 && best >= 1.5 * mean && best / followWindowBeats >= 0.05;
            }
            if (! clear)
            {
                // No clear beat at the track's tempo: a breakdown (none at any tempo), or a stretch at another tempo (a
                // much clearer one within followReach), which is a tempo that moves.
                result.windowMs.push_back(std::numeric_limits<double>::quiet_NaN());
                const double here = combIn(from, from + windowSamples, bpm);
                double elsewhere = 0.0;
                for (double r = 1.0 - followReach; r <= 1.0 + followReach + 1.0e-9; r += 0.0025)
                    if (std::abs(r - 1.0) > 0.004)
                        elsewhere = std::max(elsewhere, combIn(from, from + windowSamples, bpm * r));
                mismatch.resize(result.windowMs.size(), false);
                mismatch.back() = elsewhere > 1.5 * here && elsewhere > 0.05;
                continue;
            }
            result.windowMs.push_back(bestShift * hop / sampleRate * 1000.0);
            atEdge.resize(result.windowMs.size(), false);
            atEdge.back() = std::abs(bestShift) > 0.125 * beatFrames - 0.5;
            ++result.confident;
            offsets.push_back(bestShift * hop / sampleRate * 1000.0);
        }
        if (cancelled())
            return result;
        bool aligned = false;
        if (! offsets.empty())
        {
            auto sorted = offsets;
            std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2), sorted.end());
            const double median = sorted[sorted.size() / 2];
            for (const double ms : offsets)
                result.worstOffsetMs = std::max(result.worstOffsetMs, std::abs(ms - median));
            for (auto& ms : result.windowMs)
                ms -= median;

            atEdge.resize(result.windowMs.size(), false);
            mismatch.resize(result.windowMs.size(), false);
            const auto& w = result.windowMs;
            const auto drifting = [&w, &atEdge, &mismatch](std::size_t i)
            {
                if (mismatch[i])
                    return true;
                if (std::isnan(w[i]) || std::abs(w[i]) <= steadyMs)
                    return false;
                if (atEdge[i])
                    return true;
                const bool levelBefore = i > 0 && ! std::isnan(w[i - 1]) && std::abs(w[i] - w[i - 1]) <= plateauMs;
                const bool levelAfter = i + 1 < w.size() && ! std::isnan(w[i + 1]) && std::abs(w[i] - w[i + 1]) <= plateauMs;
                return ! (levelBefore || levelAfter);
            };
            int count = 0;
            bool run = false;
            for (std::size_t i = 0; i < w.size(); ++i)
                if (drifting(i))
                {
                    ++count;
                    run = run || (i > 0 && drifting(i - 1));
                }
            int mismatched = 0;
            for (const bool m : mismatch)
                mismatched += m ? 1 : 0;
            aligned = ! run && count * 4 <= result.confident + mismatched;
        }
        // Too little to judge (a short track, mostly breakdowns): leave the straight grid.
        if (result.confident < 2 || (result.confident + static_cast<int>(std::count(mismatch.begin(), mismatch.end(), true))) * 2 < result.windows
            || aligned)
            return result;
        result.steady = false;

        // (2) Local tempo: the comb over each window, within followReach of the track's tempo; windows without a clear
        // beat hold their neighbours' tempo.
        std::vector<std::pair<double, double>> localTempo; // window centre (sample), bpm
        {
            std::vector<double> strengths;
            for (double from = envelope.startSample; from + windowSamples <= endSample; from += hopSamples)
            {
                if (cancelled())
                    return {};
                double bestTempo = bpm, bestScore = 0.0;
                for (double r = 1.0 - followReach; r <= 1.0 + followReach + 1.0e-9; r += 0.0025)
                    if (const double s = combIn(from, from + windowSamples, bpm * r); s > bestScore)
                    {
                        bestScore = s;
                        bestTempo = bpm * r;
                    }
                const double coarse = bestTempo;
                for (double t = coarse * 0.9975; t <= coarse * 1.0025 + 1.0e-9; t += coarse * 0.00025)
                    if (const double s = combIn(from, from + windowSamples, t); s > bestScore)
                    {
                        bestScore = s;
                        bestTempo = t;
                    }
                localTempo.emplace_back(from + 0.5 * windowSamples, bestTempo);
                strengths.push_back(bestScore);
            }
            // Windows much weaker than the track's typical one (a breakdown): their comb is guessing.
            auto sorted = strengths;
            std::sort(sorted.begin(), sorted.end());
            const double typical = sorted.empty() ? 0.0 : sorted[sorted.size() / 2];
            std::vector<std::pair<double, double>> held;
            for (std::size_t w = 0; w < localTempo.size(); ++w)
                if (strengths[w] >= 0.5 * typical)
                    held.push_back(localTempo[w]);
            if (held.size() < 2)
                return { {}, true, result.windows, result.confident, result.worstOffsetMs, result.bpm };
            localTempo = std::move(held);
        }
        const auto periodAt = [&localTempo, sampleRate, hop](double sample) // frames per beat
        {
            double tempo = localTempo.front().second;
            if (sample >= localTempo.back().first)
                tempo = localTempo.back().second;
            else if (sample > localTempo.front().first)
                for (std::size_t w = 1; w < localTempo.size(); ++w)
                    if (sample <= localTempo[w].first)
                    {
                        const auto& a = localTempo[w - 1];
                        const auto& b = localTempo[w];
                        tempo = a.second + (b.second - a.second) * (sample - a.first) / (b.first - a.first);
                        break;
                    }
            return 60.0 / tempo * sampleRate / hop;
        };

        // (3) Beat tracking (Ellis 2007): each frame's score is its onset strength plus the best earlier beat's score,
        // less a penalty on the step's deviation from the local beat period; then back from the best last beat.
        std::vector<double> beats; // samples
        {
            const int frames = static_cast<int>(env.size());
            double mean = 0.0, square = 0.0;
            for (const double v : env)
            {
                mean += v;
                square += v * v;
            }
            mean /= frames;
            const double deviation = std::sqrt(std::max(1.0e-12, square / frames - mean * mean));
            constexpr double tightness = 100.0;
            std::vector<double> score(static_cast<std::size_t>(frames));
            std::vector<int> previous(static_cast<std::size_t>(frames), -1);
            for (int f = 0; f < frames; ++f)
            {
                const double period = periodAt(envelope.startSample + f * hop);
                const int lo = f - static_cast<int>(std::ceil(period * (1.0 + followReach)));
                const int hi = f - static_cast<int>(std::floor(period * (1.0 - followReach)));
                double best = 0.0;
                int from = -1;
                for (int t = std::max(0, lo); t <= hi; ++t)
                {
                    const double ratio = std::log((f - t) / period);
                    const double candidate = score[static_cast<std::size_t>(t)] - tightness * ratio * ratio;
                    if (from < 0 || candidate > best)
                    {
                        best = candidate;
                        from = t;
                    }
                }
                score[static_cast<std::size_t>(f)] = env[static_cast<std::size_t>(f)] / deviation + (from >= 0 ? best : 0.0);
                previous[static_cast<std::size_t>(f)] = from;
                if ((f & 0xffff) == 0 && cancelled())
                    return {};
            }
            const int tail = std::max(0, frames - static_cast<int>(std::ceil(periodAt(endSample))));
            int at = tail;
            for (int f = tail; f < frames; ++f)
                if (score[static_cast<std::size_t>(f)] > score[static_cast<std::size_t>(at)])
                    at = f;
            for (; at >= 0; at = previous[static_cast<std::size_t>(at)])
                beats.push_back(envelope.startSample + at * hop);
            std::reverse(beats.begin(), beats.end());
        }
        if (beats.size() < static_cast<std::size_t>(2 * followWindowBeats))
            return { {}, true, result.windows, result.confident, result.worstOffsetMs, result.bpm };

        // To the sample: a tracked beat with an onset within 30 ms (a tenth of a beat at most) is that onset; the rest
        // move by the median of those corrections (the envelope's peak lags the attack by about the same everywhere,
        // except the track's very first hit, which it reads ~20 ms late: the envelope starts on it).
        if (! onsets.empty())
        {
            const double reach = std::min(0.030 * sampleRate, 0.1 * beatSamples);
            std::vector<double> shifts;
            std::vector<bool> snapped(beats.size(), false);
            for (std::size_t i = 0; i < beats.size(); ++i)
            {
                const auto after = std::lower_bound(onsets.begin(), onsets.end(), beats[i]);
                double nearest = reach + 1.0, at = beats[i];
                if (after != onsets.end() && *after - beats[i] < nearest)
                {
                    nearest = *after - beats[i];
                    at = *after;
                }
                if (after != onsets.begin() && beats[i] - *std::prev(after) < nearest)
                {
                    nearest = beats[i] - *std::prev(after);
                    at = *std::prev(after);
                }
                if (nearest <= reach)
                {
                    shifts.push_back(at - beats[i]);
                    beats[i] = at;
                    snapped[i] = true;
                }
            }
            if (! shifts.empty())
            {
                std::nth_element(shifts.begin(), shifts.begin() + static_cast<std::ptrdiff_t>(shifts.size() / 2), shifts.end());
                const double shift = shifts[shifts.size() / 2];
                for (std::size_t i = 0; i < beats.size(); ++i)
                    if (! snapped[i])
                        beats[i] += shift;
            }
        }

        // (4) Sparse markers. Beat numbers count from the tracked beat nearest beat 1. A marker's place is a quadratic
        // fitted through the 17 tracked beats around it (a drummer's few ms of jitter average out), one every 4 bars
        // from beat 1; a 4-bar segment whose tempo differs from a neighbour's by bendPerSegment gets one every bar.
        std::size_t zero = 0;
        for (std::size_t i = 1; i < beats.size(); ++i)
            if (std::abs(beats[i] - beatOne) < std::abs(beats[zero] - beatOne))
                zero = i;
        const auto beatNumber = [zero](std::size_t i) { return static_cast<int>(i) - static_cast<int>(zero); };
        const int lastNumber = beatNumber(beats.size() - 1);
        const auto placed = [&beats, zero](int n)
        {
            constexpr int half = 8;
            const int centre = static_cast<int>(zero) + n;
            const int from = std::max(0, centre - half), to = std::min(static_cast<int>(beats.size()) - 1, centre + half);
            // Least squares y = a + b x + c x^2 with x = j - centre: solve the 3x3 normal equations.
            double s[5] = {}, t[3] = {};
            for (int j = from; j <= to; ++j)
            {
                const double x = j - centre, y = beats[static_cast<std::size_t>(j)] - beats[static_cast<std::size_t>(centre)];
                double p = 1.0;
                for (int k = 0; k < 5; ++k, p *= x)
                {
                    s[k] += p;
                    if (k < 3)
                        t[k] += p * y;
                }
            }
            const double m[3][4] = { { s[0], s[1], s[2], t[0] }, { s[1], s[2], s[3], t[1] }, { s[2], s[3], s[4], t[2] } };
            const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
                             + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
            if (std::abs(det) < 1.0e-9)
                return beats[static_cast<std::size_t>(centre)];
            const double a = (m[0][3] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][3] * m[2][2] - m[1][2] * m[2][3])
                              + m[0][2] * (m[1][3] * m[2][1] - m[1][1] * m[2][3])) / det;
            return beats[static_cast<std::size_t>(centre)] + a;
        };
        std::vector<int> numbers;
        for (int n = 0; n <= lastNumber; n += followHopBeats)
            numbers.push_back(n);
        if (numbers.size() < 2)
            return { {}, true, result.windows, result.confident, result.worstOffsetMs, result.bpm };
        std::vector<double> at;
        for (const int n : numbers)
            at.push_back(placed(n));
        std::vector<WarpMap::Marker> markers;
        const auto tempoOf = [&at](std::size_t segment) { return followHopBeats * 60.0 / (at[segment + 1] - at[segment]); };
        for (std::size_t m = 0; m < numbers.size(); ++m)
        {
            markers.push_back({ static_cast<double>(numbers[m]), at[m] / sampleRate });
            if (m + 1 >= numbers.size())
                break;
            const double here = tempoOf(m);
            const bool bends = (m > 0 && std::abs(here / tempoOf(m - 1) - 1.0) > bendPerSegment)
                            || (m + 2 < numbers.size() && std::abs(tempoOf(m + 1) / here - 1.0) > bendPerSegment);
            if (bends)
                for (int bar = 4; bar < followHopBeats; bar += 4)
                    markers.push_back({ static_cast<double>(numbers[m] + bar), placed(numbers[m] + bar) / sampleRate });
        }
        const auto map = WarpMap::fromMarkers(markers, WarpMap::straight(0.0, -1.0, -1.0));
        if (map.getMarkers() != markers)
            return { {}, true, result.windows, result.confident, result.worstOffsetMs, result.bpm }; // broke a rule: keep straight
        result.markers = std::move(markers);
        result.beats = std::move(beats);
        return result;
    }

private:
    static float maxAbsAcrossChannels(const juce::AudioBuffer<float>& buffer, int sampleIndex)
    {
        float value = 0.0f;
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            value = std::max(value, std::abs(buffer.getSample(channel, sampleIndex)));
        return value;
    }

    static std::vector<float> mixToMono(const juce::AudioBuffer<float>& buffer)
    {
        const int numSamples = buffer.getNumSamples();
        const int numChannels = buffer.getNumChannels();
        std::vector<float> mono(static_cast<std::size_t>(numSamples), 0.0f);

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const float* data = buffer.getReadPointer(channel);
            for (int i = 0; i < numSamples; ++i)
                mono[static_cast<std::size_t>(i)] += data[i];
        }

        for (auto& sample : mono)
            sample /= static_cast<float>(numChannels);

        return mono;
    }

    // The first 256-sample block whose peak reaches 0.03 (-30 dBFS); 0 without one.
    static double firstLoudSample(const juce::AudioBuffer<float>& buffer)
    {
        constexpr int hopSize = 256;
        for (int i = 0; i + hopSize < buffer.getNumSamples(); i += hopSize)
            for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
                if (buffer.getMagnitude(channel, i, hopSize) >= 0.03f)
                    return static_cast<double>(i);
        return 0.0;
    }

    static std::atomic<double>& rangeLowStorage()
    {
        static std::atomic<double> low { defaultRangeLow };
        return low;
    }

    static constexpr double analysisSeconds = 90.0; // detect() looks at most this far into the music

    struct Envelope
    {
        std::vector<double> values; // normalised positive RMS rise per hop
        double hopSeconds = 0.0;
        double startSample = 0.0;   // the sample of values[0]
    };

    // Positive rise of the RMS (window = 4 hops, hop ~3 ms) from the first sound, normalised to 1.
    static Envelope onsetEnvelope(const juce::AudioBuffer<float>& buffer, double sampleRate,
                                  double maxSeconds = analysisSeconds)
    {
        Envelope result;
        const int numSamples = buffer.getNumSamples();
        if (sampleRate <= 0.0 || numSamples < static_cast<int>(sampleRate * 2.0) || buffer.getNumChannels() <= 0)
            return result;

        double first = 0.0, last = 0.0;
        findFirstAndLastSound(buffer, sampleRate, first, last);
        const int start = static_cast<int>(first);
        const int end = static_cast<int>(std::min<double>(numSamples, start + maxSeconds * sampleRate));
        if (end - start < static_cast<int>(sampleRate * 2.0))
            return result;

        const int hop = std::max(16, static_cast<int>(std::lround(sampleRate * 0.003)));
        const int window = hop * 4;
        const auto mono = mixToMono(buffer);
        const int frames = (end - start - window) / hop;
        if (frames < 16)
            return result;

        std::vector<double> rms(static_cast<std::size_t>(frames));
        for (int f = 0; f < frames; ++f)
        {
            double sum = 0.0;
            const int from = start + f * hop;
            for (int i = from; i < from + window; ++i)
                sum += static_cast<double>(mono[static_cast<std::size_t>(i)]) * mono[static_cast<std::size_t>(i)];
            rms[static_cast<std::size_t>(f)] = std::sqrt(sum / window);
        }

        result.values.assign(static_cast<std::size_t>(frames), 0.0);
        double peak = 0.0;
        for (int f = 1; f < frames; ++f)
        {
            const double rise = std::max(0.0, rms[static_cast<std::size_t>(f)] - rms[static_cast<std::size_t>(f - 1)]);
            result.values[static_cast<std::size_t>(f)] = rise;
            peak = std::max(peak, rise);
        }
        // Attacks must be real: the largest rise at least 5% of the mean level. A steady tone's RMS only
        // ripples (a tiny fraction of a percent), and normalising that ripple would invent a rhythm.
        double meanRms = 0.0;
        for (const double r : rms)
            meanRms += r;
        meanRms /= static_cast<double>(frames);
        if (peak <= 1.0e-9 || peak < 0.05 * meanRms)
        {
            result.values.clear();
            return result;
        }

        // A light triangular smoothing (5 frames, ~15 ms wide) so an attack spans a few frames:
        // fractional lags then interpolate between comparable values instead of cutting a
        // one-frame spike, which would favour tempos whose lags land near whole frames.
        {
            const auto raw = result.values;
            const double weights[] = { 1.0, 2.0, 3.0, 2.0, 1.0 };
            peak = 0.0;
            for (int f = 0; f < frames; ++f)
            {
                double sum = 0.0;
                for (int k = -2; k <= 2; ++k)
                    if (f + k >= 0 && f + k < frames)
                        sum += weights[k + 2] * raw[static_cast<std::size_t>(f + k)];
                result.values[static_cast<std::size_t>(f)] = sum / 9.0;
                peak = std::max(peak, sum / 9.0);
            }
        }
        for (auto& v : result.values)
            v /= peak;

        // No rhythm without attacks: fewer than 8 clear peaks (a held tone, a fade, silence plus
        // noise) means there is nothing to find, and normalising would only magnify noise. "Clear" is
        // measured against the 99th percentile (at least 2% of the largest rise), not the largest rise
        // alone: one huge click or edit (a mash-up) would otherwise put every real beat under the bar.
        double loud = 1.0;
        {
            auto sorted = result.values;
            const auto at = sorted.begin() + static_cast<std::ptrdiff_t>(0.99 * static_cast<double>(sorted.size() - 1));
            std::nth_element(sorted.begin(), at, sorted.end());
            loud = std::max(*at, 0.02); // never below 2% of the largest rise (a near-silent file)
        }
        int peaks = 0;
        for (int f = 1; f + 1 < frames && peaks < 8; ++f)
        {
            const double v = result.values[static_cast<std::size_t>(f)];
            if (v >= 0.3 * loud && v >= result.values[static_cast<std::size_t>(f - 1)] && v > result.values[static_cast<std::size_t>(f + 1)])
                ++peaks;
        }
        if (peaks < 8)
        {
            result.values.clear();
            return result;
        }

        result.hopSeconds = hop / sampleRate;
        // An RMS window reacts to an attack about half a window after it starts.
        result.startSample = start + window * 0.5;
        return result;
    }

    // Best-phase comb energy per beat at `bpm`; writes the phase (in samples) when asked.
    static double combOverEnvelope(const Envelope& envelope, double sampleRate, double bpm, double* phaseSamples)
    {
        const double hopSamples = envelope.hopSeconds * sampleRate;
        const double beatFrames = 60.0 / bpm * sampleRate / hopSamples;
        const double frames = static_cast<double>(envelope.values.size()) - 1.0;
        double bestPhase = 0.0, bestEnergy = -1.0;
        int beats = 0;
        for (double phase = 0.0; phase < beatFrames; phase += 0.5)
        {
            double energy = 0.0;
            int count = 0;
            for (double frame = phase; frame < frames; frame += beatFrames, ++count)
                energy += sampleEnvelope(envelope.values, frame);
            if (energy > bestEnergy)
            {
                bestEnergy = energy;
                bestPhase = phase;
                beats = count;
            }
        }
        if (phaseSamples != nullptr)
            *phaseSamples = envelope.startSample + bestPhase * hopSamples;
        return beats > 0 ? bestEnergy / beats : 0.0;
    }

    // Half a beat (in samples) when the audio below 120 Hz is clearly louder just after the beats half a
    // beat from `phase` than just after the beats at it, else 0. Level, not attack: the kick is the
    // loudest thing in the lows (and the bass usually ducks under it), while an off-beat bass note or
    // open hat can have the sharper attack.
    static double kickPhaseCorrection(const juce::AudioBuffer<float>& buffer, double sampleRate, double bpm, double phase)
    {
        auto mono = mixToMono(buffer);
        juce::IIRFilter lowA, lowB; // 4th order: two 2nd-order low-passes at 120 Hz
        lowA.setCoefficients(juce::IIRCoefficients::makeLowPass(sampleRate, 120.0));
        lowB.setCoefficients(juce::IIRCoefficients::makeLowPass(sampleRate, 120.0));
        lowA.processSamples(mono.data(), static_cast<int>(mono.size()));
        lowB.processSamples(mono.data(), static_cast<int>(mono.size()));

        const double beatSamples = 60.0 / bpm * sampleRate;
        const int window = static_cast<int>(0.04 * sampleRate); // the kick's body: 40 ms after the beat
        // A negative tempo walked the beats backwards, before the audio (a crash): no correction without a sane
        // tempo and phase.
        if (! std::isfinite(beatSamples) || beatSamples < 1.0 || ! std::isfinite(phase) || window <= 0
            || mono.size() <= static_cast<std::size_t>(window))
            return 0.0;
        const auto levelAt = [&mono, beatSamples, window](double start)
        {
            double sum = 0.0;
            long count = 0;
            while (start < 0.0)
                start += beatSamples;
            for (double beat = start; beat >= 0.0 && beat + window < static_cast<double>(mono.size()); beat += beatSamples)
            {
                const auto from = static_cast<std::size_t>(beat);
                if (from + static_cast<std::size_t>(window) > mono.size())
                    break;
                for (int i = 0; i < window; ++i)
                    sum += static_cast<double>(mono[from + static_cast<std::size_t>(i)]) * mono[from + static_cast<std::size_t>(i)];
                count += window;
            }
            return count > 0 ? sum / static_cast<double>(count) : 0.0;
        };
        const double here = levelAt(phase);
        const double opposite = levelAt(phase + 0.5 * beatSamples);
        return opposite > 1.25 * here ? 0.5 * beatSamples : 0.0;
    }

    static double sampleEnvelope(const std::vector<double>& env, double position)
    {
        const auto index = static_cast<std::size_t>(position);
        if (position < 0.0 || index + 1 >= env.size())
            return 0.0;
        const double frac = position - static_cast<double>(index);
        return env[index] + frac * (env[index + 1] - env[index]);
    }

    // Mean product of the envelope with itself shifted by a fractional lag.
    static double autocorrelateFractional(const std::vector<double>& env, double lag)
    {
        const int count = static_cast<int>(static_cast<double>(env.size()) - lag - 1.0);
        if (lag < 1.0 || count <= 0)
            return 0.0;
        double sum = 0.0;
        for (int i = 0; i < count; ++i)
            sum += env[static_cast<std::size_t>(i)] * sampleEnvelope(env, i + lag);
        return sum / count;
    }

    static double autocorrelate(const std::vector<double>& onset, int numFrames, int lag)
    {
        if (lag < 1 || lag >= numFrames)
            return 0.0;

        double score = 0.0;

        for (int frame = 0; frame + lag < numFrames; ++frame)
            score += onset[static_cast<std::size_t>(frame)]
                   * onset[static_cast<std::size_t>(frame + lag)];

        return score;
    }
};
}
