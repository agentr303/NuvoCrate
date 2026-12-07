#pragma once

// The pitch of a one-shot (a bass, an 808, a kick's tone, a lead, a pluck, a key): NuvoCrate's own tracker, for the
// root note a sampler or a key match needs.
//
//  1. The body: from 25 ms past the loudest moment (the attack's click and sweep are not the note) to where the sound
//     has fallen 45 dB, at most 2.5 s.
//  2. Frames of YIN (de Cheveigne & Kawahara 2002: the cumulative-mean-normalised difference, its first dip under a
//     threshold, parabolic interpolation), computed through the FFT, with windows of 2.5 periods of the lowest pitch:
//     down to 25 Hz (below an 88-key piano's lowest A), so sub-basses and 808s read in their own octave.
//     A second pass reads the note found again with windows of 2.5 of its own periods (at least 15 ms), so a short kick
//     gets frames to its end and a glide is followed to where it settles.
//  3. The settled pitch: frames are joined into runs that hold one pitch (within a third of a semitone from frame to
//     frame); the run with the most periodic energy is the note, its value the weighted median. An 808's drop and a
//     kick's sweep come before the run, and don't move it.
//  4. A check on the whole body's spectrum: how much of its energy sits on this pitch's harmonics. A chord, a noise or
//     a pitch that's only the common period of several notes (a major triad's two-octaves-down) falls short, and is
//     reported as polyphonic or unpitched instead of as a note: a wrong note given with confidence is the mistake to
//     avoid, and none is better than one.
//
// First, two notes at once (a power chord's fifth, a fourth, a third, a sixth): two harmonic series a musical interval
// apart (P5 2:3, P4 3:4, M3 4:5, m3 5:6, M6 3:5, m6 5:8, M10 2:5) that hold the body's energy between them, while the
// harmonics of the period they share that belong to neither are empty (a single note, even one without its
// fundamental, has them). Both notes are reported. Which is the root is a convention: the lower for a fifth or a third,
// the upper for a fourth or a sixth (each is a fifth or a third turned over), and only the first is sure: labels of
// fourths name the lower note almost as often as the upper.

#include <juce_audio_basics/juce_audio_basics.h>

namespace nuvo::analysis
{
struct PitchReading
{
    double midi = -1.0;       // the note with its cents (A4 = 69); -1: no pitch
    double confidence = 0.0;  // 0..1
    bool polyphonic = false;  // several notes at once (a chord, a stab): `midi` is not its root
    double harmonicity = 0.0; // share of the body's spectral energy on the pitch's harmonics
    double coverage = 0.0;    // share of the body's energy in the pitch's run
    double clarity = 0.0;     // 1 - YIN's dip, over the run
    double dominance = 0.0;   // the run's share of all the pitched frames
    double lowShare = 0.0;    // share of the harmonic energy in harmonics 1..3
    double candidate = -1.0;  // the pitch the checks were made on (also when it is not reported)
    // Two notes at once: both (`midi` is the root dyadRootIsUpper gives, its confidence 0.75, or 0.5 for the upper);
    // -1: not two notes.
    double lower = -1.0, upper = -1.0;
    // The lowest note heard (MIDI): the body's lowest spectral peak within 10 dB of its strongest below 1.2 kHz (a
    // chord's bass, which names it: C under Eb G Bb is Cm7, not Eb). -1: none (a short or quiet sound).
    double lowest = -1.0;
};

// The root of two notes: the upper for a fourth, a minor or a major sixth (a fifth or a third turned over), else the
// lower.
bool dyadRootIsUpper(double lower, double upper);

struct PitchOptions
{
    double minHz = 25.0, maxHz = 2100.0;
    // Diagnostics: each frame's time (s), pitch (MIDI, -1 unvoiced), clarity and level.
    std::vector<std::array<double, 4>>* track = nullptr;
};

PitchReading trackOneShotPitch(const juce::AudioBuffer<float>& audio, double sampleRate, const PitchOptions& options = {});

// For tests: YIN's cumulative-mean-normalised difference of `x` (frame of `window` samples from `x[0]`, lags 0..maxLag;
// `x` holds window + maxLag samples), computed through the FFT.
std::vector<double> yinDifference(const float* x, int window, int maxLag);
} // namespace nuvo::analysis
