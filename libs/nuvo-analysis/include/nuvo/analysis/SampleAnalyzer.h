#pragma once

// One sample, analysed (NUVOCRATE_PLAN.md section 3). The single entry point the app's analysis pool and
// nuvocrate-cli call. It allocates: run it on a worker, never an audio thread. It never writes to the source file.
//
// The pieces, all reused, in the order they run:
//   tempo and beat 1   NuvoDeck BpmDetector::estimateTempo (onset autocorrelation, whole-file comb)
//   hits               NuvoDeck TransientDetector (to the sample; also the percussiveness)
//   loop tempo         new here: whole numbers of bars from the length, scored by BpmDetector::combScore, with the
//                      file name and the WAV acid / AIFF Apple Loops metadata as tie-breakers (LoopTempo below)
//   key and mode       Mode Match's streaming KeyAnalyzer (NuvoDeck KeyDetector's frame code plus the 35-100 Hz bass
//                      peaks and the bass/chord tonic stage) and ModeDetector
//   one-shot root      Mode Match's SpiralAnalyzer (YIN and harmonic grouping), read over the sound's body
//   chord stabs        Mode Match's chord path (major, minor, 7, dim, sus4)
//   energy             NuvoDeck EnergyScore (raw; ranked against the library at query time)
//   features           new here: a 32-value timbre/rhythm vector for "find similar" (phase 4)

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "SampleHints.h"

namespace nuvo::analysis
{
// Bump when any reading below would change for the same file: rows with an older version are analysed again.
inline constexpr int analysisVersion = 6; // 2: one-shot kind from names first; 3: a key in the file name is used,
                                           //    and major/minor weighs the harmonics' leak (sampleKey); 4: one-shot pitch
                                           //    (OneShotPitch.h), and one hit is not a loop; 5: two notes at once
                                           // 6: a named tempo that makes whole bars of the length wins

enum class SampleType { unknown = 0, oneShot = 1, loop = 2 };
enum class SampleKind { unknown = 0, drums = 1, tonal = 2, fx = 3 };

// Metadata read from the file itself (WAV acid / smpl chunks, AIFF Apple Loops basc chunk). 0 / -1 when absent.
struct EmbeddedMetadata
{
    double bpm = 0.0;
    double beats = 0.0;
    int rootNote = -1; // MIDI
    int numerator = 0, denominator = 0;
    bool oneShot = false, loop = false;
    juce::String keyText; // Apple Loops key text, when present
};

struct Reading
{
    double value = 0.0;
    double confidence = 0.0; // 0..1
};

struct SampleInfo
{
    // The file
    double sampleRate = 0.0;
    int channels = 0;
    juce::int64 lengthSamples = 0;
    double durationSeconds = 0.0;

    // What it is
    SampleType type = SampleType::unknown;
    SampleKind kind = SampleKind::unknown;
    double percussiveness = 0.0;

    // Tempo (loops)
    double bpm = 0.0;           // 0: none
    double bpmConfidence = 0.0;
    double bars = 0.0;          // whole bars when the loop is whole bars, else beats / 4 (0: none)
    int beatsPerBar = 4;
    double beatOneSeconds = 0.0;
    juce::String bpmSource;     // "analysis", "file name", "acid", "apple loops"

    // Key (tonal loops and long one-shots)
    int key = -1;               // 0..11 major, 12..23 minor (rk key index); -1 none
    juce::String keyName;       // "A minor", "D Dorian", "Cm7"
    juce::String camelot;       // "8A" (for a mode: the major/minor key with the same notes)
    double keyConfidence = 0.0;
    juce::String keySource;     // "chroma", "bass tonic", "mode stage", "chord", "YIN root", "file name"
    double tuningCents = 0.0;

    // Root (one-shots)
    double rootMidi = -1.0;     // with cents; -1 none
    int chord = -1;             // rk chord index; -1 none
    double rootConfidence = 0.0;
    double lowerMidi = -1.0, upperMidi = -1.0; // two notes at once (a fifth, a fourth, a third): both; the root is one

    // Other
    double energyRaw = 0.0;
    std::vector<double> onsetsSeconds;      // hits, for slicing
    std::array<float, 32> features {};      // see SampleFeatures in SampleAnalyzer.cpp
    std::array<std::uint8_t, 256> overview {}; // peak per 1/256 of the sample, 0..255 (sqrt scale)
    std::array<std::uint8_t, 256> tone {};     // where the sound sits, low to high, per 1/256: see makeTone

    // The file name's readings, and whether they disagree with the analysis (the browser's "≠").
    SampleHints hints;
    bool bpmDisagrees = false, keyDisagrees = false;

    int version = analysisVersion;
    bool ok = false;
    juce::String error;
};

struct AnalysisOptions
{
    double tempoRangeLow = 88.0;   // tempos are folded into [low, 2 low] when nothing else decides (NuvoDeck's default)
    double maxSeconds = 300.0;     // longer files are analysed over their first five minutes
    const std::atomic<bool>* cancel = nullptr;
    // A key the file name states with its mode ("Gm", "F#min", "A major", "8A") is the sample's key: a pack's label is
    // more reliable than reading the key from a lone bass line or arp. Off for benchmarks that score the detector.
    bool useNameKey = true;
};

// The whole pipeline on decoded audio. `fileName` and `folders` feed the hints (may be empty).
// The waveform's colour: for each 1/256 of the sample, where its sound sits from low to high, as 1..255 (the
// magnitude-weighted centre of its spectrum on a log-frequency scale from 40 Hz to 12 kHz); 0 where it is silent.
std::array<std::uint8_t, 256> makeTone(const std::vector<float>& mono, double sampleRate);
std::array<std::uint8_t, 256> makeTone(const juce::AudioBuffer<float>& audio, double sampleRate);

SampleInfo analyseSample(const juce::AudioBuffer<float>& audio, double sampleRate, const juce::String& fileName,
                         const juce::String& folders = {}, const EmbeddedMetadata& meta = {}, const AnalysisOptions& options = {});

// ---- Pieces, exposed for the tests ------------------------------------------------------------------------------------
struct LoopTempo
{
    double bpm = 0.0;
    double beats = 0.0;       // the loop's length in beats (whole bars x beatsPerBar when it is whole bars)
    bool wholeBars = false;
    double confidence = 0.0;
    juce::String source;
};

// `detected`: BpmDetector::estimateTempo's precise tempo (0 when none). `hintBpm`: the file name's or metadata's tempo
// (0: none). Picks the whole-bar reading of the file's length nearest the detected tempo, in the octave the hint names
// (or, without one, the octave [rangeLow, 2 rangeLow]).
LoopTempo loopTempoFromLength(const juce::AudioBuffer<float>& audio, double sampleRate, double durationSeconds,
                              double detected, double hintBpm, double rangeLow, int beatsPerBar = 4);



juce::String noteNameWithOctave(double midi); // "F1", "C#3"
juce::String centsText(double midi);          // "-12 ct" (empty within +-2 cents)
} // namespace nuvo::analysis
