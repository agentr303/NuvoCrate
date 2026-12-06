#include <nuvo/analysis/SampleFile.h>

namespace nuvo::analysis
{
namespace
{
juce::String value(const juce::StringPairArray& values, const char* key) { return values.getValue(key, {}); }
} // namespace

DecodedSample decodeSample(juce::AudioFormatManager& formats, const juce::File& file, double maxSeconds)
{
    DecodedSample out;
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    if (reader == nullptr)
    {
        out.error = "not a readable audio file";
        return out;
    }
    out.sampleRate = reader->sampleRate;
    const auto length = std::min<juce::int64>(reader->lengthInSamples, static_cast<juce::int64>(maxSeconds * reader->sampleRate));
    if (length <= 0 || reader->numChannels == 0 || reader->sampleRate <= 0.0)
    {
        out.error = "empty audio";
        return out;
    }
    const int channels = static_cast<int>(std::min<unsigned int>(reader->numChannels, 2u)); // more than stereo: the first two
    out.audio.setSize(channels, static_cast<int>(length));
    reader->read(&out.audio, 0, static_cast<int>(length), 0, true, channels > 1);

    out.format = reader->getFormatName().upToFirstOccurrenceOf(" ", false, false).toUpperCase();
    if (out.format == "WAVE")
        out.format = "WAV";
    if (reader->bitsPerSample > 0 && ! reader->usesFloatingPointData)
        out.format << " " << static_cast<int>(reader->bitsPerSample) << "-bit";
    else if (reader->usesFloatingPointData)
        out.format << " 32-bit float";

    const auto& md = reader->metadataValues;
    auto& m = out.meta;
    // WAV acid chunk.
    if (md.containsKey(juce::WavAudioFormat::acidTempo) || md.containsKey(juce::WavAudioFormat::acidBeats))
    {
        m.oneShot = value(md, juce::WavAudioFormat::acidOneShot).getIntValue() != 0;
        const double tempo = value(md, juce::WavAudioFormat::acidTempo).getDoubleValue();
        const double beats = value(md, juce::WavAudioFormat::acidBeats).getDoubleValue();
        if (! m.oneShot && tempo >= 40.0 && tempo <= 300.0 && beats > 0.0)
        {
            m.bpm = tempo;
            m.beats = beats;
            m.loop = true;
        }
        m.numerator = value(md, juce::WavAudioFormat::acidNumerator).getIntValue();
        m.denominator = value(md, juce::WavAudioFormat::acidDenominator).getIntValue();
        if (value(md, juce::WavAudioFormat::acidRootSet).getIntValue() != 0)
            m.rootNote = value(md, juce::WavAudioFormat::acidRootNote).getIntValue();
    }
    // AIFF Apple Loops (basc): beats but no tempo; the tempo is the length over the beats.
    if (md.containsKey(juce::AiffAudioFormat::appleBeats))
    {
        m.oneShot = value(md, juce::AiffAudioFormat::appleOneShot).getIntValue() != 0;
        const double beats = value(md, juce::AiffAudioFormat::appleBeats).getDoubleValue();
        const double seconds = static_cast<double>(reader->lengthInSamples) / reader->sampleRate;
        if (! m.oneShot && beats > 0.0 && seconds > 0.0)
        {
            m.beats = beats;
            m.bpm = beats * 60.0 / seconds;
            m.loop = true;
        }
        m.numerator = value(md, juce::AiffAudioFormat::appleNumerator).getIntValue();
        m.denominator = value(md, juce::AiffAudioFormat::appleDenominator).getIntValue();
        if (value(md, juce::AiffAudioFormat::appleRootSet).getIntValue() != 0)
            m.rootNote = value(md, juce::AiffAudioFormat::appleRootNote).getIntValue();
        m.keyText = value(md, juce::AiffAudioFormat::appleKey);
        if (m.keyText.isEmpty() && m.loop)
            m.keyText = "apple loops";
    }
    // smpl chunk: the unity note, for one-shots without an acid root. JUCE fills a default of 60 when it writes, so
    // only a value other than 60 is taken as a reading.
    if (m.rootNote < 0 && md.containsKey("MidiUnityNote"))
        if (const int unity = value(md, "MidiUnityNote").getIntValue(); unity > 0 && unity < 128 && unity != 60)
            m.rootNote = unity;

    out.ok = true;
    return out;
}

SampleInfo analyseFile(juce::AudioFormatManager& formats, const juce::File& file, const juce::File& root, const AnalysisOptions& options)
{
    auto decoded = decodeSample(formats, file, options.maxSeconds);
    if (! decoded.ok)
    {
        SampleInfo info;
        info.error = decoded.error;
        info.hints = parseHints(file.getFileName());
        return info;
    }
    juce::String folders;
    if (root != juce::File() && file.isAChildOf(root))
        folders = file.getParentDirectory().getRelativePathFrom(root);
    return analyseSample(decoded.audio, decoded.sampleRate, file.getFileName(), folders, decoded.meta, options);
}
} // namespace nuvo::analysis
