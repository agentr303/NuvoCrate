// nuvocrate-cli: the analysis without the app (NUVOCRATE_PLAN.md phase 0).
//
//   nuvocrate-cli --analyze <file or folder> [--json] [--range-low 88]
//       Prints each sample's readings (type, tempo, bars, key, root, energy, file-name hints and disagreements).
//   nuvocrate-cli --benchmark <labels.csv> [--range-low 88]
//       Scores a labelled set. CSV columns: path,bpm,key  (bpm 0 or empty for a one-shot; key as "Am", "F#", "8A" or
//       empty). Paths are relative to the CSV's folder. Reports tempo accuracy (within 0.5 BPM, and allowing octave
//       errors) and the MIREX weighted key score (1 same, 0.5 fifth, 0.3 relative, 0.2 parallel).

#include <juce_audio_formats/juce_audio_formats.h>

#include <nuvo/analysis/SampleFile.h>
#include <nuvo/analysis/rk/KeyTypes.h>

using namespace nuvo::analysis;

namespace
{
juce::String typeText(SampleType t) { return t == SampleType::loop ? "loop" : t == SampleType::oneShot ? "one-shot" : "?"; }
juce::String kindText(SampleKind k)
{
    switch (k)
    {
        case SampleKind::drums: return "drums";
        case SampleKind::tonal: return "tonal";
        case SampleKind::fx: return "fx";
        default: return "?";
    }
}

juce::var toJson(const juce::File& file, const SampleInfo& s)
{
    auto* o = new juce::DynamicObject();
    o->setProperty("file", file.getFullPathName());
    o->setProperty("ok", s.ok);
    if (s.error.isNotEmpty())
        o->setProperty("error", s.error);
    o->setProperty("type", typeText(s.type));
    o->setProperty("kind", kindText(s.kind));
    o->setProperty("duration", s.durationSeconds);
    o->setProperty("bpm", s.bpm);
    o->setProperty("bpmConfidence", s.bpmConfidence);
    o->setProperty("bpmSource", s.bpmSource);
    o->setProperty("bars", s.bars);
    o->setProperty("key", s.keyName);
    o->setProperty("camelot", s.camelot);
    o->setProperty("keyConfidence", s.keyConfidence);
    o->setProperty("keySource", s.keySource);
    o->setProperty("root", s.rootMidi >= 0.0 ? noteNameWithOctave(s.rootMidi) + " " + centsText(s.rootMidi) : juce::String());
    o->setProperty("rootMidi", s.rootMidi);
    o->setProperty("tuningCents", s.tuningCents);
    o->setProperty("percussiveness", s.percussiveness);
    o->setProperty("energyRaw", s.energyRaw);
    o->setProperty("hits", static_cast<int>(s.onsetsSeconds.size()));
    o->setProperty("hintBpm", s.hints.bpm);
    o->setProperty("hintKey", s.hints.key ? rk::keyLongName(rk::keyIndex(s.hints.key->tonic, s.hints.key->minor)) : juce::String());
    o->setProperty("tags", s.hints.tags.joinIntoString(","));
    o->setProperty("bpmDisagrees", s.bpmDisagrees);
    o->setProperty("keyDisagrees", s.keyDisagrees);
    return juce::var(o);
}

void printLine(const juce::File& file, const SampleInfo& s)
{
    juce::String line;
    line << file.getFileName().paddedRight(' ', 40).substring(0, 40) << "  ";
    if (! s.ok)
    {
        std::cout << line << "ERROR " << s.error << "\n";
        return;
    }
    line << typeText(s.type).paddedRight(' ', 9) << kindText(s.kind).paddedRight(' ', 6);
    line << (s.bpm > 0.0 ? juce::String(s.bpm, 2) + " BPM" : juce::String("-")).paddedRight(' ', 12);
    line << (s.bars > 0.0 ? juce::String(s.bars, s.bars == std::floor(s.bars) ? 0 : 2) + " bars" : juce::String()).paddedRight(' ', 10);
    if (s.keyName.isNotEmpty())
        line << (s.keyName + " " + s.camelot).paddedRight(' ', 22);
    else if (s.rootMidi >= 0.0)
        line << (noteNameWithOctave(s.rootMidi) + " " + centsText(s.rootMidi)).paddedRight(' ', 22);
    else
        line << juce::String("-").paddedRight(' ', 22);
    line << "perc " << juce::String(s.percussiveness, 2) << "  E " << juce::String(s.energyRaw, 2);
    if (s.bpmDisagrees)
        line << "  [name says " << s.hints.bpm << " BPM]";
    if (s.keyDisagrees && s.hints.key)
        line << "  [name says " << rk::keyLongName(rk::keyIndex(s.hints.key->tonic, s.hints.key->minor)) << "]";
    std::cout << line << "\n";
}

juce::Array<juce::File> collect(const juce::File& target)
{
    juce::Array<juce::File> files;
    if (target.existsAsFile())
        files.add(target);
    else if (target.isDirectory())
        for (const auto& entry : juce::RangedDirectoryIterator(target, true, "*", juce::File::findFiles))
            if (sampleExtensions().contains(entry.getFile().getFileExtension().toLowerCase()))
                files.add(entry.getFile());
    files.sort();
    return files;
}

double mirexScore(int truth, int estimate)
{
    if (truth < 0 || estimate < 0)
        return 0.0;
    if (truth == estimate)
        return 1.0;
    const int tt = rk::keyTonic(truth), te = rk::keyTonic(estimate);
    const bool mt = rk::keyIsMinor(truth), me = rk::keyIsMinor(estimate);
    if (mt == me && ((te - tt + 12) % 12 == 7 || (tt - te + 12) % 12 == 7))
        return 0.5;
    if (rk::relativeKey(truth) == estimate)
        return 0.3;
    if (tt == te && mt != me)
        return 0.2;
    return 0.0;
}

int runBenchmark(const juce::File& csv, const AnalysisOptions& options)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    juce::StringArray lines;
    csv.readLines(lines);
    int tempoItems = 0, tempoExact = 0, tempoOctave = 0, keyItems = 0;
    double keyScore = 0.0;
    for (const auto& raw : lines)
    {
        const auto line = raw.trim();
        if (line.isEmpty() || line.startsWithChar('#') || line.startsWithIgnoreCase("path,"))
            continue;
        juce::StringArray cols;
        cols.addTokens(line, ",", "\"");
        const auto file = csv.getParentDirectory().getChildFile(cols[0].unquoted().trim());
        const double bpm = cols[1].trim().getDoubleValue();
        const auto keyText = cols[2].trim();
        const auto info = analyseFile(formats, file, {}, options);
        if (bpm > 0.0)
        {
            ++tempoItems;
            if (std::abs(info.bpm - bpm) <= 0.5)
                ++tempoExact;
            for (double r : { 0.5, 1.0, 2.0 })
                if (std::abs(info.bpm - bpm * r) <= 0.5 * r)
                {
                    ++tempoOctave;
                    break;
                }
        }
        if (keyText.isNotEmpty())
        {
            const auto hint = parseKeyToken(keyText);
            const int truth = hint && hint->explicitMode ? rk::keyIndex(hint->tonic, hint->minor) : -1;
            if (truth >= 0)
            {
                ++keyItems;
                keyScore += mirexScore(truth, info.key);
            }
        }
        printLine(file, info);
    }
    std::cout << "\nTempo: " << tempoExact << " / " << tempoItems << " within 0.5 BPM ("
              << juce::String(tempoItems ? 100.0 * tempoExact / tempoItems : 0.0, 1) << " %), " << tempoOctave
              << " allowing octaves\n";
    std::cout << "Key: MIREX weighted " << juce::String(keyItems ? 100.0 * keyScore / keyItems : 0.0, 1) << " % over "
              << keyItems << " labelled\n";
    return 0;
}
} // namespace

int main(int argc, char* argv[])
{
    juce::StringArray args;
    for (int i = 1; i < argc; ++i)
        args.add(juce::CharPointer_UTF8(argv[i]));

    AnalysisOptions options;
    if (const int i = args.indexOf("--range-low"); i >= 0 && i + 1 < args.size())
        options.tempoRangeLow = args[i + 1].getDoubleValue();

    if (const int i = args.indexOf("--benchmark"); i >= 0 && i + 1 < args.size())
        return runBenchmark(juce::File::getCurrentWorkingDirectory().getChildFile(args[i + 1]), options);

    if (const int i = args.indexOf("--analyze"); i >= 0 && i + 1 < args.size())
    {
        const auto target = juce::File::getCurrentWorkingDirectory().getChildFile(args[i + 1]);
        const bool json = args.contains("--json");
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        juce::Array<juce::var> results;
        const auto root = target.isDirectory() ? target : target.getParentDirectory();
        for (const auto& file : collect(target))
        {
            const auto info = analyseFile(formats, file, root, options);
            if (json)
                results.add(toJson(file, info));
            else
                printLine(file, info);
        }
        if (json)
            std::cout << juce::JSON::toString(juce::var(results)) << "\n";
        return 0;
    }

    std::cout << "nuvocrate-cli " << NC_VERSION_STRING << "\n"
              << "  --analyze <file or folder> [--json] [--range-low 88]\n"
              << "  --benchmark <labels.csv> [--range-low 88]\n";
    return 1;
}
