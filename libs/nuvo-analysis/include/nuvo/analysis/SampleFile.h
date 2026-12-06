#pragma once

// Decoding a sample file for analysis, with what the file says about itself (NUVOCRATE_PLAN.md section 3, step 4):
// the WAV acid chunk (tempo, beats, one-shot, root), the smpl chunk's unity note, and an AIFF's Apple Loops basc chunk
// (beats, one-shot, root, key). The file is opened read-only and never written.

#include <juce_audio_formats/juce_audio_formats.h>

#include "SampleAnalyzer.h"

namespace nuvo::analysis
{
struct DecodedSample
{
    juce::AudioBuffer<float> audio;
    double sampleRate = 0.0;
    EmbeddedMetadata meta;
    juce::String format; // "WAV 24-bit", "FLAC 16-bit", "MP3"
    bool ok = false;
    juce::String error;
};

// The extensions the library scans (lower case, with the dot).
inline const juce::StringArray& sampleExtensions()
{
    static const juce::StringArray e { ".wav", ".wave", ".aif", ".aiff", ".flac", ".mp3", ".ogg" };
    return e;
}

// Reads at most `maxSeconds`. `formats` must have the basic formats registered (registerBasicFormats).
DecodedSample decodeSample(juce::AudioFormatManager& formats, const juce::File& file, double maxSeconds = 300.0);

// Analyse a file end to end: decode, then analyseSample with the file name and the folders under `root` (which may be
// a non-existent File for none).
SampleInfo analyseFile(juce::AudioFormatManager& formats, const juce::File& file, const juce::File& root = {},
                       const AnalysisOptions& options = {});
} // namespace nuvo::analysis
