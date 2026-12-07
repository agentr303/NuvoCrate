// nuvo-analysis: the sample stages (file-name hints, loop tempo, loop or one-shot, key, one-shot root, metadata) and
// the playback render, on synthesised audio with known answers.

#include "TestSupport.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <nuvo/analysis/Loudness.h>
#include <nuvo/analysis/PlaybackRender.h>
#include <nuvo/analysis/SampleFile.h>
#include <nuvo/analysis/rk/KeyTypes.h>

using namespace nuvo::analysis;

// ---- File-name hints -------------------------------------------------------------------------------------------------
TEST("hints: tempo, key, bars and type from file names")
{
    auto h = parseHints("Bass_Rolling_124_Am.wav", "Bass/Rolling");
    CHECK_NEAR(h.bpm, 124.0, 1e-9);
    CHECK(h.key.has_value() && h.key->tonic == 9 && h.key->minor && h.key->explicitMode);
    CHECK(h.tags.contains("Bass") && h.tags.contains("Rolling"));
    CHECK(h.type == SampleHints::Type::loop);

    h = parseHints("DL Shuffle Full 124bpm 4bars.wav");
    CHECK_NEAR(h.bpm, 124.0, 1e-9);
    CHECK(h.bpmMarked);
    CHECK(h.bars == 4);
    CHECK(h.tags.contains("Drums") && h.tags.contains("Shuffle"));

    h = parseHints("Keys_Rhodes_Chords_Cmaj_98.wav");
    CHECK(h.key && h.key->tonic == 0 && ! h.key->minor);
    CHECK_NEAR(h.bpm, 98.0, 1e-9);

    h = parseHints("Lead_Acid_303_128_Fm.wav");
    CHECK_NEAR(h.bpm, 128.0, 1e-9); // 303 is a machine, not a tempo
    CHECK(h.key && h.key->tonic == 5 && h.key->minor);

    h = parseHints("808_Long_F.wav");
    CHECK(h.bpm == 0.0);
    CHECK(h.key && h.key->tonic == 5 && ! h.key->explicitMode); // a bare letter: a root hint only
    CHECK(h.tags.contains("808"));

    h = parseHints("Vox Chop - Hey (F#minor) 8A.wav");
    CHECK(h.key && h.key->tonic == 6 && h.key->minor);

    h = parseHints("Pad_Bb_major_90.aif");
    CHECK(h.key && h.key->tonic == 10 && ! h.key->minor && h.key->explicitMode);

    h = parseHints("Stab_8A.wav");
    CHECK(h.key && h.key->tonic == 9 && h.key->minor);
    h = parseHints("Stab_12B.wav");
    CHECK(h.key && h.key->tonic == 4 && ! h.key->minor); // 12B = E major

    h = parseHints("Kick_Tight_04_oneshot.wav");
    CHECK(h.type == SampleHints::Type::oneShot);
    CHECK(h.bpm == 0.0);
    CHECK(h.tags.contains("Kick"));

    h = parseHints("bass-sub-(87.5bpm).wav");
    CHECK_NEAR(h.bpm, 87.5, 1e-9);

    h = parseHints("snare a.wav"); // a lower-case word is not a key
    CHECK(! h.key.has_value());
}

// ---- Loop tempo ------------------------------------------------------------------------------------------------------
TEST("loop tempo: drum loops at common tempos, 1 to 4 bars, 44.1 and 48 kHz")
{
    for (double rate : { 44100.0, 48000.0 })
        for (double bpm : { 98.0, 110.0, 124.0, 128.0, 140.0, 174.0 })
            for (int bars : { 1, 2, 4 })
            {
                const auto loop = nctest::drumLoop(bpm, bars, rate, static_cast<unsigned>(bpm) + bars);
                const auto info = analyseSample(loop, rate, "Drum_Loop.wav");
                const auto what = juce::String(bpm) + " BPM " + juce::String(bars) + " bars @" + juce::String(rate);
                CHECK_MSG(info.type == SampleType::loop, what);
                CHECK_MSG(std::abs(info.bpm - bpm) < 0.5, what + " read " + juce::String(info.bpm, 3));
                CHECK_MSG(std::abs(info.bars - bars) < 1e-6, what + " bars " + juce::String(info.bars));
                CHECK_MSG(info.kind == SampleKind::drums, what);
            }
}

TEST("loop tempo: the file name settles the octave the tempo range would fold")
{
    const double rate = 44100.0;
    const auto loop = nctest::drumLoop(85.0, 2, rate);
    // Without a hint the default range 88-176 reads 170 (4 bars at 170 is the same length as 2 bars at 85).
    const auto plain = analyseSample(loop, rate, "Groove.wav");
    CHECK_NEAR(plain.bpm, 170.0, 0.5);
    CHECK_NEAR(plain.bars, 4.0, 1e-6);
    // With "85" in the name: 85, and no disagreement (an octave is not one).
    const auto named = analyseSample(loop, rate, "Groove_85.wav");
    CHECK_NEAR(named.bpm, 85.0, 0.5);
    CHECK_NEAR(named.bars, 2.0, 1e-6);
    CHECK(! named.bpmDisagrees);
    CHECK(named.bpmSource == "file name");
    // A name that is not a whole-bar reading of the length is flagged, and the analysis is kept.
    const auto wrong = analyseSample(loop, rate, "Groove_93bpm.wav");
    CHECK_NEAR(wrong.bpm, 170.0, 0.5);
    CHECK(wrong.bpmDisagrees);
}

TEST("loop or one-shot")
{
    const double rate = 48000.0;
    CHECK(analyseSample(nctest::pitchedHit(41.0, 1.2, rate, 3.0), rate, "Sub.wav").type == SampleType::oneShot);
    CHECK(analyseSample(nctest::noiseHit(0.3, rate), rate, "Clap.wav").type == SampleType::oneShot);
    CHECK(analyseSample(nctest::drumLoop(124.0, 2, rate), rate, "x.wav").type == SampleType::loop);
    // A loop named one-shot stays a one-shot (the name is taken at its word for type).
    CHECK(analyseSample(nctest::drumLoop(124.0, 2, rate), rate, "x_oneshot.wav").type == SampleType::oneShot);
}

// ---- Key -------------------------------------------------------------------------------------------------------------
TEST("key: tonal loops in major and minor keys")
{
    const double rate = 44100.0;
    int correct = 0, total = 0;
    for (int tonic = 0; tonic < 12; tonic += 1)
        for (bool minor : { false, true })
        {
            const auto loop = nctest::tonalLoop(tonic, minor, 120.0, 4, rate);
            const auto info = analyseSample(loop, rate, "Keys_Loop.wav");
            ++total;
            const int expected = rk::keyIndex(tonic, minor);
            if (info.key == expected)
                ++correct;
            else
                std::cout << "    key " << rk::keyLongName(expected) << " read " << info.keyName << " (" << info.keySource << ")\n";
            CHECK(info.type == SampleType::loop);
            CHECK(info.kind == SampleKind::tonal);
            CHECK(info.camelot.isNotEmpty());
        }
    std::cout << "    keys: " << correct << " / " << total << "\n";
    CHECK(correct >= total - 2); // synthetic, but every key should read; allow two near-misses
}

TEST("key: the file name's key is checked, a relative key is not a disagreement")
{
    const double rate = 44100.0;
    const auto loop = nctest::tonalLoop(9, true, 120.0, 4, rate); // A minor
    CHECK(! analyseSample(loop, rate, "Chords_120_Am.wav").keyDisagrees);
    CHECK(! analyseSample(loop, rate, "Chords_120_Cmaj.wav").keyDisagrees); // relative major
    CHECK(analyseSample(loop, rate, "Chords_120_F#m.wav").keyDisagrees);
}

// ---- One-shot root ---------------------------------------------------------------------------------------------------
TEST("one-shot root: notes from 808 to lead range, with cents")
{
    const double rate = 48000.0;
    for (double midi : { 29.0 - 0.12, 33.0, 40.0, 52.0 + 0.2, 64.0, 76.0 })
    {
        const auto hit = nctest::pitchedHit(midi, 1.0, rate, 2.5);
        const auto info = analyseSample(hit, rate, "Hit.wav");
        CHECK_MSG(info.type == SampleType::oneShot, juce::String(midi));
        CHECK_MSG(std::abs(info.rootMidi - midi) < 0.1, "midi " + juce::String(midi, 2) + " read " + juce::String(info.rootMidi, 2));
    }
    CHECK(noteNameWithOctave(29.0) == "F1");
    CHECK(centsText(29.0 - 0.12).contains("12"));
    CHECK(centsText(29.01).isEmpty());
}

TEST("one-shot root: noise has none")
{
    const double rate = 48000.0;
    const auto info = analyseSample(nctest::noiseHit(0.4, rate), rate, "Clap_02.wav");
    CHECK(info.rootMidi < 0.0);
    CHECK(info.kind == SampleKind::drums);
}

// ---- Metadata --------------------------------------------------------------------------------------------------------
TEST("metadata: a WAV acid chunk's tempo and beats are read and win")
{
    const double rate = 44100.0;
    const auto loop = nctest::drumLoop(126.0, 2, rate);
    auto dir = juce::File::createTempFile("nc-meta");
    dir.createDirectory();
    const auto file = dir.getChildFile("Loop_no_tempo.wav");
    {
        std::unordered_map<juce::String, juce::String> md;
        md.emplace(juce::WavAudioFormat::acidOneShot, "0");
        md.emplace(juce::WavAudioFormat::acidRootSet, "0");
        md.emplace(juce::WavAudioFormat::acidStretch, "1");
        md.emplace(juce::WavAudioFormat::acidDiskBased, "0");
        md.emplace(juce::WavAudioFormat::acidizerFlag, "0");
        md.emplace(juce::WavAudioFormat::acidRootNote, "60");
        md.emplace(juce::WavAudioFormat::acidBeats, "8");
        md.emplace(juce::WavAudioFormat::acidDenominator, "4");
        md.emplace(juce::WavAudioFormat::acidNumerator, "4");
        md.emplace(juce::WavAudioFormat::acidTempo, "126");
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream(file.createOutputStream());
        auto options = juce::AudioFormatWriterOptions {}
                           .withSampleRate(rate)
                           .withNumChannels(2)
                           .withBitsPerSample(24)
                           .withMetadataValues(md);
        auto writer = wav.createWriterFor(stream, options);
        CHECK(writer != nullptr);
        if (writer != nullptr)
            writer->writeFromAudioSampleBuffer(loop, 0, loop.getNumSamples());
    }
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const auto decoded = decodeSample(formats, file);
    CHECK(decoded.ok);
    CHECK_NEAR(decoded.meta.bpm, 126.0, 1e-6);
    CHECK_NEAR(decoded.meta.beats, 8.0, 1e-6);
    const auto info = analyseFile(formats, file);
    CHECK(info.type == SampleType::loop);
    CHECK_NEAR(info.bpm, 126.0, 1e-6);
    CHECK(info.bpmSource == "acid");
    CHECK(decoded.format.startsWith("WAV 24"));
    dir.deleteRecursively();
}

// ---- Playback render -------------------------------------------------------------------------------------------------
TEST("render: a loop comes out exactly its beats long at the target tempo and rate")
{
    const auto loop = nctest::drumLoop(124.0, 2, 44100.0);
    PlaybackRequest r;
    r.sourceRate = 44100.0;
    r.sourceBpm = 124.0;
    r.sourceBeats = 8.0;
    r.targetRate = 48000.0;
    r.targetBpm = 130.0;
    const auto out = renderForPlayback(loop, r);
    CHECK(out->loop);
    CHECK(out->audio.getNumChannels() == 2);
    CHECK(out->audio.getNumSamples() == static_cast<int>(std::lround(8.0 * 60.0 / 130.0 * 48000.0)));
    CHECK_NEAR(out->samplesPerBeat(), 48000.0 * 60.0 / 130.0, 1e-9);
    CHECK(out->audio.getMagnitude(0, out->audio.getNumSamples()) > 0.1f);
}

TEST("render: the key shift and a change of sample rate keep the pitch right")
{
    // A 440 Hz tone as a 2-bar "loop" at 120 BPM, 44.1 kHz; rendered at 48 kHz, 100 BPM, +2 semitones.
    const double srcRate = 44100.0;
    juce::AudioBuffer<float> tone(1, static_cast<int>(std::lround(8 * 0.5 * srcRate)));
    for (int i = 0; i < tone.getNumSamples(); ++i)
        tone.setSample(0, i, static_cast<float>(0.5 * std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * i / srcRate)));
    PlaybackRequest r;
    r.sourceRate = srcRate;
    r.sourceBpm = 120.0;
    r.sourceBeats = 8.0;
    r.targetRate = 48000.0;
    r.targetBpm = 100.0;
    r.semitones = 2.0;
    const auto out = renderForPlayback(tone, r);
    const double hz = nctest::measureHz(out->audio, 48000.0, out->audio.getNumSamples() / 4, 3 * out->audio.getNumSamples() / 4);
    CHECK_NEAR(hz, 440.0 * std::pow(2.0, 2.0 / 12.0), 2.0);
}

TEST("render: a one-shot is resampled to its pitch")
{
    const auto hit = nctest::pitchedHit(57.0, 0.5, 44100.0, 1.0, 1); // A3 = 220 Hz, a pure sine
    PlaybackRequest r;
    r.sourceRate = 44100.0;
    r.targetRate = 48000.0;
    r.semitones = 12.0;
    const auto out = renderForPlayback(hit, r);
    CHECK(! out->loop);
    const double hz = nctest::measureHz(out->audio, 48000.0, 0, out->audio.getNumSamples() / 2);
    CHECK_NEAR(hz, 440.0, 2.0);
    CHECK_NEAR(out->audio.getNumSamples(), 0.5 * 48000.0 / 2.0, 4.0); // an octave up plays in half the time
}

TEST("analysis: the overview and features are filled and loudness-independent")
{
    const double rate = 44100.0;
    auto loop = nctest::drumLoop(124.0, 1, rate);
    const auto a = analyseSample(loop, rate, "a.wav");
    loop.applyGain(0.25f);
    const auto b = analyseSample(loop, rate, "a.wav");
    int nonZero = 0;
    for (auto v : a.overview)
        nonZero += v > 0 ? 1 : 0;
    CHECK(nonZero > 100);
    double diff = 0.0;
    for (std::size_t i = 0; i < a.features.size(); ++i)
        diff += std::abs(a.features[i] - b.features[i]);
    CHECK(diff < 0.05);
}

TEST("analysis: the waveform's colour follows where the sound sits")
{
    const double rate = 44100.0;
    const auto tone = [rate](double hz, float gain) {
        std::vector<float> m(static_cast<std::size_t>(rate));
        for (std::size_t i = 0; i < m.size(); ++i)
            m[i] = gain * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * hz * static_cast<double>(i) / rate));
        return nuvo::analysis::makeTone(m, rate);
    };
    const auto mean = [](const std::array<std::uint8_t, 256>& t) {
        double s = 0.0;
        int n = 0;
        for (auto v : t)
            if (v > 0)
            {
                s += v;
                ++n;
            }
        return n > 0 ? s / n : 0.0;
    };
    const double low = mean(tone(60.0, 0.5f)), mid = mean(tone(700.0, 0.5f)), high = mean(tone(8000.0, 0.5f));
    CHECK(low > 0.0 && low < 50.0);
    CHECK(mid > low + 60.0);
    CHECK(high > mid + 60.0);
    CHECK_NEAR(mean(tone(700.0, 0.05f)), mid, 2.0); // not loudness
    const auto silent = nuvo::analysis::makeTone(std::vector<float>(44100, 0.0f), rate);
    CHECK(mean(silent) == 0.0);

    // In the analysis: a loop of drums has colour across it.
    const auto a = analyseSample(nctest::drumLoop(124.0, 1, rate), rate, "a.wav");
    int coloured = 0;
    for (auto v : a.tone)
        coloured += v > 0 ? 1 : 0;
    CHECK(coloured > 100);
}

int main(int argc, char* argv[])
{
    return nctest::runAllTests(argc > 1 ? juce::String(argv[1]) : juce::String());
}

namespace
{
// Signal-to-(noise + distortion) of a sine at `freq` in the middle half of `b` (channel 0), in dB: a least-squares
// fit of the sine (any phase and level), and what is left over is the error.
double sineSnr(const juce::AudioBuffer<float>& b, double rate, double freq)
{
    const int n = b.getNumSamples(), from = n / 4, to = 3 * n / 4;
    const float* x = b.getReadPointer(0);
    double ss = 0, sc = 0, cc = 0, xs = 0, xc = 0;
    for (int i = from; i < to; ++i)
    {
        const double w = 2.0 * juce::MathConstants<double>::pi * freq * i / rate;
        const double s = std::sin(w), c = std::cos(w);
        ss += s * s; sc += s * c; cc += c * c; xs += x[i] * s; xc += x[i] * c;
    }
    const double det = ss * cc - sc * sc;
    const double a = (xs * cc - xc * sc) / det, bb = (xc * ss - xs * sc) / det;
    double sig = 0, err = 0;
    for (int i = from; i < to; ++i)
    {
        const double w = 2.0 * juce::MathConstants<double>::pi * freq * i / rate;
        const double fit = a * std::sin(w) + bb * std::cos(w);
        sig += fit * fit;
        err += (x[i] - fit) * (x[i] - fit);
    }
    return 10.0 * std::log10(sig / std::max(err, 1e-30));
}

juce::AudioBuffer<float> sine(double freq, double rate, int length, float level = 0.5f)
{
    juce::AudioBuffer<float> b(2, length);
    for (int i = 0; i < length; ++i)
    {
        const float v = level * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * freq * i / rate));
        b.setSample(0, i, v);
        b.setSample(1, i, v);
    }
    return b;
}
} // namespace

TEST("render quality: clean when nothing changes, and when only the sample rate does")
{
    using namespace nuvo::analysis;
    // A 4-beat loop at 120 BPM whose length holds a whole number of cycles of 1 kHz... (2 s = 2000 cycles).
    for (const double srcRate : { 44100.0, 48000.0 })
        for (const double dstRate : { 44100.0, 48000.0, 96000.0 })
        {
            const auto src = sine(1000.0, srcRate, static_cast<int>(2.0 * srcRate));
            PlaybackRequest r;
            r.sourceRate = srcRate;
            r.sourceBpm = 120.0;
            r.sourceBeats = 4.0;
            r.targetRate = dstRate;
            r.targetBpm = 120.0;
            const auto out = renderForPlayback(src, r);
            const double snr = sineSnr(out->audio, dstRate, 1000.0);
            std::cout << "  loop " << srcRate << " -> " << dstRate << ", same tempo: " << juce::String(snr, 1) << " dB\n";
            CHECK_MSG(snr > (srcRate == dstRate ? 120.0 : 80.0), juce::String(snr, 1));
        }
    // One-shot, 1 kHz, sample-rate change only.
    for (const double dstRate : { 44100.0, 96000.0 })
    {
        PlaybackRequest r;
        r.sourceRate = 48000.0;
        r.targetRate = dstRate;
        const auto out = renderForPlayback(sine(1000.0, 48000.0, 48000), r);
        const double snr = sineSnr(out->audio, dstRate, 1000.0);
        std::cout << "  one-shot 48000 -> " << dstRate << ": " << juce::String(snr, 1) << " dB\n";
        CHECK_MSG(snr > 80.0, juce::String(snr, 1));
    }
    // Content above the new Nyquist (23 kHz in a 48 kHz file, played at 44.1 kHz) must be filtered, not folded down.
    {
        PlaybackRequest r;
        r.sourceRate = 48000.0;
        r.targetRate = 44100.0;
        const auto out = renderForPlayback(sine(23000.0, 48000.0, 48000), r);
        const auto rms = out->audio.getRMSLevel(0, out->audio.getNumSamples() / 4, out->audio.getNumSamples() / 2);
        const double db = juce::Decibels::gainToDecibels(rms / (0.5f / std::sqrt(2.0f)), -200.0f);
        std::cout << "  23 kHz at 48k played at 44.1k leaks: " << juce::String(db, 1) << " dB\n";
        CHECK_MSG(db < -60.0, juce::String(db, 1));
    }
    // Stretched (a real tempo change) and pitched: shown for reference; the stretch is never transparent.
    {
        PlaybackRequest r;
        r.sourceRate = 44100.0;
        r.sourceBpm = 120.0;
        r.sourceBeats = 4.0;
        r.targetRate = 44100.0;
        r.targetBpm = 126.0;
        const auto out = renderForPlayback(sine(1000.0, 44100.0, 88200), r);
        const double snr = sineSnr(out->audio, 44100.0, 1000.0);
        std::cout << "  loop 120 -> 126 BPM (stretched): " << juce::String(snr, 1) << " dB\n";
        CHECK_MSG(snr > 30.0, juce::String(snr, 1));
    }
}

TEST("loop phase: a loop file starts on its bar, whatever hits first")
{
    using namespace nuvo::analysis;
    for (double bpm : { 98.0, 124.0, 128.0, 174.0 })
        for (int bars : { 1, 2 })
        {
            const double rate = 44100.0;
            auto loop = nctest::drumLoop(bpm, bars, rate, static_cast<unsigned>(bpm) + bars);
            // A pickup: the first beat's kick is gone, so the loop opens on an off-beat hat (as many breaks do).
            const int beat = static_cast<int>(60.0 / bpm * rate);
            loop.clear(0, beat / 2);
            const auto info = analyseSample(loop, rate, "Break_Loop.wav");
            std::cout << "  " << bpm << " BPM " << bars << " bars: beat one at " << juce::String(info.beatOneSeconds * 1000.0, 1) << " ms\n";
            CHECK_MSG(info.type == SampleType::loop, juce::String(bpm));
            CHECK_MSG(info.beatOneSeconds == 0.0, juce::String(bpm) + " BPM: " + juce::String(info.beatOneSeconds * 1000.0, 1) + " ms");
        }
}

// ---- Loudness and first sound ----------------------------------------------------------------------------------------
namespace
{
juce::AudioBuffer<float> sine(double hz, float amp, double seconds, double rate, int channels = 2)
{
    juce::AudioBuffer<float> b(channels, static_cast<int>(seconds * rate));
    for (int c = 0; c < channels; ++c)
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample(c, i, amp * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * hz * i / rate)));
    return b;
}
} // namespace

TEST("loudness: BS.1770 readings of reference sines")
{
    // A 997 Hz sine at full scale in both channels reads 0 LUFS (EBU Tech 3341); at -20 dBFS, -20 LUFS.
    for (double rate : { 44100.0, 48000.0, 96000.0 })
    {
        const auto full = measureLoudness(sine(997.0, 1.0f, 5.0, rate), rate);
        CHECK_NEAR(full.integrated, 0.0, 0.15);
        CHECK_NEAR(full.maxMomentary, 0.0, 0.15);
        CHECK_NEAR(measureLoudness(sine(997.0, 0.1f, 5.0, rate), rate).integrated, -20.0, 0.15);
    }
    // Mono is dual mono: the same as the stereo file.
    CHECK_NEAR(measureLoudness(sine(997.0, 0.1f, 5.0, 48000.0, 1), 48000.0).integrated, -20.0, 0.15);
    // One channel only: 3 dB down.
    auto left = sine(997.0, 0.1f, 5.0, 48000.0);
    left.clear(1, 0, left.getNumSamples());
    CHECK_NEAR(measureLoudness(left, 48000.0).integrated, -23.01, 0.15);
    // The gate: two seconds of tone and eight of near silence read as the tone. The 17 blocks inside the tone and the
    // three that overlap its end (75, 50, 25 % tone) pass the gates: 10 log10(18.5 / 20) below the tone.
    auto gated = sine(997.0, 0.1f, 10.0, 48000.0);
    gated.applyGain(96000, gated.getNumSamples() - 96000, 0.0001f);
    CHECK_NEAR(measureLoudness(gated, 48000.0).integrated, -20.0 + 10.0 * std::log10(18.5 / 20.0), 0.05);
    // Silence.
    juce::AudioBuffer<float> silent(2, 48000);
    silent.clear();
    CHECK(measureLoudness(silent, 48000.0).integrated <= -100.0);
    CHECK(levelMatchGain(measureLoudness(silent, 48000.0), true) == 1.0f);
}

TEST("loudness: level matching brings loud and quiet to the same level, within the peak ceiling")
{
    const double rate = 44100.0;
    auto loud = nctest::drumLoop(124.0, 2, rate);
    loud.applyGain(0.9f / loud.getMagnitude(0, loud.getNumSamples()));
    auto quiet = loud;
    quiet.applyGain(0.1f); // -20 dB
    const auto rl = measureLoudness(loud, rate), rq = measureLoudness(quiet, rate);
    CHECK_NEAR(rl.integrated - rq.integrated, 20.0, 0.05);
    // A low target, so the quiet one can be raised without reaching the ceiling.
    const float gl = levelMatchGain(rl, true, -30.0), gq = levelMatchGain(rq, true, -30.0);
    CHECK_NEAR(rl.integrated + 20.0 * std::log10(gl), -30.0, 0.05);
    CHECK_NEAR(rq.integrated + 20.0 * std::log10(gq), -30.0, 0.05);
    // A boost stops where the peak reaches -1 dBFS: peak at -6.9 dBFS, asked for 10 dB more.
    auto half = loud;
    half.applyGain(0.5f);
    const auto rh2 = measureLoudness(half, rate);
    const float g = levelMatchGain(rh2, true, rh2.integrated + 10.0);
    CHECK(g > 1.0f);
    CHECK_NEAR(20.0 * std::log10(rh2.peak * g), -1.0, 0.01);
    // Never more than +12 dB.
    auto faint = loud;
    faint.applyGain(0.001f);
    CHECK(levelMatchGain(measureLoudness(faint, rate), true, 0.0, 100.0) <= std::pow(10.0f, 12.0f / 20.0f) + 1e-4f);
    // A one-shot is matched by its loudest moment, not by its tail.
    const auto hit = nctest::pitchedHit(48.0, 2.0, rate, 6.0);
    const auto rh = measureLoudness(hit, rate);
    CHECK(rh.maxMomentary > rh.integrated);
    CHECK_NEAR(rh.maxMomentary + 20.0 * std::log10(levelMatchGain(rh, false, -25.0)), -25.0, 0.05);
}

TEST("loudness: a one-shot's first sound")
{
    const double rate = 48000.0;
    const auto hit = nctest::noiseHit(0.3, rate);
    juce::AudioBuffer<float> padded(hit.getNumChannels(), hit.getNumSamples() + 4800);
    padded.clear();
    for (int c = 0; c < hit.getNumChannels(); ++c)
        padded.copyFrom(c, 4800, hit, c, 0, hit.getNumSamples());
    // 100 ms of silence, less a millisecond of preroll.
    CHECK_NEAR(firstSoundSample(padded, rate), 4800 - 48, 2);
    // A hit that starts at once, or after less than 5 ms, is left alone.
    CHECK(firstSoundSample(hit, rate) == 0);
    juce::AudioBuffer<float> nudged(hit.getNumChannels(), hit.getNumSamples() + 96);
    nudged.clear();
    for (int c = 0; c < hit.getNumChannels(); ++c)
        nudged.copyFrom(c, 96, hit, c, 0, hit.getNumSamples());
    CHECK(firstSoundSample(nudged, rate) == 0);
    // Room noise before the hit (60 dB down) is not the first sound.
    juce::Random r(5);
    for (int c = 0; c < padded.getNumChannels(); ++c)
        for (int i = 0; i < 4800; ++i)
            padded.setSample(c, i, 0.001f * (r.nextFloat() * 2.0f - 1.0f));
    CHECK_NEAR(firstSoundSample(padded, rate), 4800 - 48, 2);
    juce::AudioBuffer<float> silent(2, 1000);
    silent.clear();
    CHECK(firstSoundSample(silent, rate) == 0);
}
