// nuvocrate-cli: the analysis without the app (NUVOCRATE_PLAN.md phase 0).
//
//   nuvocrate-cli --analyze <file or folder> [--json] [--range-low 88]
//       Prints each sample's readings (type, tempo, bars, key, root, energy, file-name hints and disagreements).
//   nuvocrate-cli --benchmark <labels.csv> [--range-low 88] [--jobs N] [--results out.csv]
//       Scores a labelled set. CSV columns: path,bpm,key  (bpm 0 or empty for a one-shot; key as "Am", "F#", "8A" or
//       empty). Paths are relative to the CSV's folder (or absolute). Reports tempo accuracy (within 0.5 BPM, and
//       allowing octave errors), the MIREX weighted key score (1 same, 0.5 fifth, 0.3 relative, 0.2 parallel) and the
//       key errors by kind and by the stage that read the key. The key is read from the audio only (a key in the file
//       name is not used), so a set labelled from file names scores the detector. --results writes one line per file.
//   nuvocrate-cli --tag-names <names.tsv> [--dictionary tag-dictionary.json]
//       The auto tags for each line "folders<TAB>file name" (folders under the watched root, '/' separated), printed as
//       "folders<TAB>file name<TAB>Tag, Tag". With --dictionary, the user's words, renames and removals are laid over the
//       built-in words, as the app does. For tuning the tag dictionary against a library's names.
//   nuvocrate-cli --pitch-bench <labels.csv> [--jobs N] [--results out.csv]
//       Scores one-shot pitch: the one-shot pitch tracker and the full analysis (with its chord
//       and metadata fallbacks), by category. CSV columns: path,truth,category; truth "midi:45.1" (the note, octave
//       included), "pc:9" (a pitch class: a note named without its octave), "chord:0" (a chord's root) or "none" (no
//       pitch). "Confident wrong" counts wrong readings given with confidence 0.6 or more: the mistakes that matter.

#include <atomic>
#include <map>
#include <thread>

#include <juce_audio_formats/juce_audio_formats.h>

#include <nuvo/analysis/OneShotPitch.h>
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

juce::String keyErrorKind(int truth, int estimate)
{
    if (estimate < 0)
        return "none";
    if (truth == estimate)
        return "exact";
    const int tt = rk::keyTonic(truth), te = rk::keyTonic(estimate);
    const bool mt = rk::keyIsMinor(truth), me = rk::keyIsMinor(estimate);
    if (mt == me && ((te - tt + 12) % 12 == 7 || (tt - te + 12) % 12 == 7))
        return "fifth";
    if (rk::relativeKey(truth) == estimate)
        return "relative";
    if (tt == te)
        return mt ? "parallel (minor read as major)" : "parallel (major read as minor)";
    return "other";
}

int runBenchmark(const juce::File& csv, AnalysisOptions options, int jobs, const juce::File& resultsFile)
{
    options.useNameKey = false; // score the detector, not the labels
    struct Item
    {
        juce::File file;
        double bpm = 0.0;
        int truth = -1;
        SampleInfo info;
    };
    std::vector<Item> items;
    juce::StringArray lines;
    csv.readLines(lines);
    for (const auto& raw : lines)
    {
        const auto line = raw.trim();
        if (line.isEmpty() || line.startsWithChar('#') || line.startsWithIgnoreCase("path,"))
            continue;
        juce::StringArray cols;
        cols.addTokens(line, ",", "\"");
        Item it;
        it.file = csv.getParentDirectory().getChildFile(cols[0].unquoted().trim());
        it.bpm = cols[1].trim().getDoubleValue();
        if (const auto hint = parseKeyToken(cols[2].trim()); hint && hint->explicitMode)
            it.truth = rk::keyIndex(hint->tonic, hint->minor);
        items.push_back(it);
    }

    std::atomic<std::size_t> next { 0 };
    std::vector<std::thread> threads;
    for (int t = 0; t < std::max(1, jobs); ++t)
        threads.emplace_back([&] {
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            for (auto i = next++; i < items.size(); i = next++)
                items[i].info = analyseFile(formats, items[i].file, {}, options);
        });
    for (auto& t : threads)
        t.join();

    int tempoItems = 0, tempoExact = 0, tempoOctave = 0, keyItems = 0;
    double keyScore = 0.0;
    std::map<juce::String, int> kinds;
    std::map<juce::String, std::pair<int, int>> bySource; // exact, all
    juce::String results = "path,truth,estimate,kind,source,confidence,type\n";
    for (const auto& it : items)
    {
        const auto& info = it.info;
        if (it.bpm > 0.0)
        {
            ++tempoItems;
            if (std::abs(info.bpm - it.bpm) <= 0.5)
                ++tempoExact;
            for (double r : { 0.5, 1.0, 2.0 })
                if (std::abs(info.bpm - it.bpm * r) <= 0.5 * r)
                {
                    ++tempoOctave;
                    break;
                }
        }
        if (it.truth >= 0)
        {
            ++keyItems;
            keyScore += mirexScore(it.truth, info.key);
            const auto kind = keyErrorKind(it.truth, info.key);
            ++kinds[kind];
            auto& src = bySource[info.keySource.isEmpty() ? juce::String("(none)") : info.keySource];
            src.first += kind == "exact" ? 1 : 0;
            ++src.second;
            results << "\"" << it.file.getFullPathName() << "\"," << rk::keyShortName(it.truth) << "," << rk::keyShortName(info.key) << ","
                    << kind << "," << info.keySource << "," << juce::String(info.keyConfidence, 2) << "," << typeText(info.type);
            results << "\n";
        }
        if (resultsFile == juce::File())
            printLine(it.file, info);
    }
    if (resultsFile != juce::File())
        resultsFile.replaceWithText(results);
    std::cout << "\nTempo: " << tempoExact << " / " << tempoItems << " within 0.5 BPM ("
              << juce::String(tempoItems ? 100.0 * tempoExact / tempoItems : 0.0, 1) << " %), " << tempoOctave
              << " allowing octaves\n";
    std::cout << "Key: MIREX weighted " << juce::String(keyItems ? 100.0 * keyScore / keyItems : 0.0, 1) << " % over "
              << keyItems << " labelled\n";
    for (const auto& [kind, n] : kinds)
        std::cout << "  " << juce::String(n).paddedLeft(' ', 5) << "  " << kind << "\n";
    std::cout << "By stage (exact / read):\n";
    for (const auto& [source, n] : bySource)
        std::cout << "  " << juce::String(n.first).paddedLeft(' ', 5) << " / " << juce::String(n.second).paddedRight(' ', 6) << source << "\n";
    return 0;
}
int runPitchBench(const juce::File& csv, int jobs, const juce::File& resultsFile)
{
    struct Reading
    {
        double midi = -1.0, confidence = 0.0;
    };
    struct Item
    {
        juce::File file;
        juce::String truth, category;
        Reading tracker, full;
        juce::String source, type;
        bool polyphonic = false;
        PitchReading raw;
    };
    std::vector<Item> items;
    juce::StringArray lines;
    csv.readLines(lines);
    for (const auto& raw : lines)
    {
        const auto line = raw.trim();
        if (line.isEmpty() || line.startsWithChar('#') || line.startsWithIgnoreCase("path,"))
            continue;
        juce::StringArray cols;
        cols.addTokens(line, ",", "\"");
        Item it;
        it.file = csv.getParentDirectory().getChildFile(cols[0].unquoted().trim());
        it.truth = cols[1].trim();
        it.category = cols[2].trim();
        items.push_back(it);
    }
    std::atomic<std::size_t> next { 0 };
    std::vector<std::thread> threads;
    for (int t = 0; t < std::max(1, jobs); ++t)
        threads.emplace_back([&] {
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            for (auto i = next++; i < items.size(); i = next++)
            {
                auto& it = items[i];
                const auto decoded = decodeSample(formats, it.file, 30.0);
                if (! decoded.ok)
                    continue;
                const auto p = trackOneShotPitch(decoded.audio, decoded.sampleRate);
                it.tracker = { p.midi, p.confidence };
                it.polyphonic = p.polyphonic;
                it.raw = p;
                AnalysisOptions options;
                options.useNameKey = false;
                const auto info = analyseSample(decoded.audio, decoded.sampleRate, it.file.getFileName(), {}, decoded.meta, options);
                it.full = { info.rootMidi, info.rootConfidence };
                it.source = info.keySource;
                it.type = typeText(info.type);
            }
        });
    for (auto& t : threads)
        t.join();

    // exact: the note (octave too, for midi truths); class: the pitch class with the octave wrong; wrong; none.
    const auto judge = [](const juce::String& truth, const Reading& r) -> juce::String {
        const bool has = r.midi >= 0.0;
        if (truth == "none")
            return has ? "wrong" : "exact";
        if (! has)
            return "none";
        const double value = truth.fromFirstOccurrenceOf(":", false, false).getDoubleValue();
        const int pc = ((static_cast<int>(std::lround(r.midi)) % 12) + 12) % 12;
        if (truth.startsWith("midi:"))
        {
            if (std::abs(r.midi - value) < 0.5)
                return "exact";
            return pc == ((static_cast<int>(std::lround(value)) % 12) + 12) % 12 ? "octave" : "wrong";
        }
        return pc == static_cast<int>(value) ? "exact" : "wrong";
    };
    struct Tally
    {
        int items = 0, exact = 0, octave = 0, wrong = 0, none = 0, confidentWrong = 0;
        void add(const juce::String& j, double confidence)
        {
            ++items;
            exact += j == "exact";
            octave += j == "octave";
            wrong += j == "wrong";
            none += j == "none";
            confidentWrong += (j == "wrong" || j == "octave") && confidence >= 0.6;
        }
    };
    std::map<juce::String, std::array<Tally, 2>> byCategory;
    std::array<Tally, 2> all;
    juce::String results = "path,truth,category,tracker,tracker_conf,polyphonic,full,full_conf,candidate,clarity,coverage,dominance,harmonicity,lowshare,source,type,lower,upper\n";
    double centsErr = 0.0;
    int centsN = 0;
    for (const auto& it : items)
    {
        const Reading* rs[2] = { &it.tracker, &it.full };
        for (int m = 0; m < 2; ++m)
        {
            const auto j = judge(it.truth, *rs[m]);
            byCategory[it.category][static_cast<std::size_t>(m)].add(j, rs[m]->confidence);
            all[static_cast<std::size_t>(m)].add(j, rs[m]->confidence);
        }
        if (it.truth.startsWith("midi:") && judge(it.truth, it.tracker) == "exact")
        {
            centsErr += std::abs(it.tracker.midi - it.truth.substring(5).getDoubleValue()) * 100.0;
            ++centsN;
        }
        results << "\"" << it.file.getFullPathName() << "\"," << it.truth << "," << it.category << "," << juce::String(it.tracker.midi, 2) << "," << juce::String(it.tracker.confidence, 2)
                << "," << (it.polyphonic ? 1 : 0) << "," << juce::String(it.full.midi, 2) << "," << juce::String(it.full.confidence, 2) << ","
                << juce::String(it.raw.candidate, 2) << "," << juce::String(it.raw.clarity, 2) << "," << juce::String(it.raw.coverage, 2) << ","
                << juce::String(it.raw.dominance, 2) << "," << juce::String(it.raw.harmonicity, 2) << "," << juce::String(it.raw.lowShare, 2) << ","
                << it.source << "," << it.type << "," << juce::String(it.raw.lower, 2) << "," << juce::String(it.raw.upper, 2) << "\n";
    }
    if (resultsFile != juce::File())
        resultsFile.replaceWithText(results);
    const auto row = [](const juce::String& name, const std::array<Tally, 2>& t) {
        std::cout << name.paddedRight(' ', 22).substring(0, 22);
        for (const auto& x : t)
            std::cout << " | " << juce::String(x.exact).paddedLeft(' ', 4) << juce::String(x.octave).paddedLeft(' ', 4)
                      << juce::String(x.wrong).paddedLeft(' ', 4) << juce::String(x.none).paddedLeft(' ', 4)
                      << juce::String(x.confidentWrong).paddedLeft(' ', 4);
        std::cout << " | " << t[0].items << "\n";
    };
    std::cout << "                       |  pitch tracker       |  full analysis       |\n"
              << "category               |   ok oct wrg non cnf |   ok oct wrg non cnf | items\n";
    for (const auto& [cat, t] : byCategory)
        row(cat, t);
    row("ALL", all);
    std::cout << "(ok: the note; oct: right pitch class, wrong octave; wrg: wrong; non: no reading; cnf: wrong at confidence >= 0.6)\n";
    if (centsN > 0)
        std::cout << "Tracker's mean error on notes it got right: " << juce::String(centsErr / centsN, 1) << " cents\n";
    return 0;
}
} // namespace

int main(int argc, char* argv[])
{
    juce::StringArray args;
    for (int i = 1; i < argc; ++i)
        args.add(juce::CharPointer_UTF8(argv[i]));

    if (const int i = args.indexOf("--tag-names"); i >= 0 && i + 1 < args.size())
    {
        TagDictionary dictionary;
        if (const int j = args.indexOf("--dictionary"); j >= 0 && j + 1 < args.size())
            dictionary.applyOverrides(juce::JSON::parse(juce::File::getCurrentWorkingDirectory().getChildFile(args[j + 1]).loadFileAsString()));
        juce::StringArray lines;
        juce::File::getCurrentWorkingDirectory().getChildFile(args[i + 1]).readLines(lines);
        for (const auto& line : lines)
        {
            if (line.trim().isEmpty())
                continue;
            const auto folders = line.upToFirstOccurrenceOf("\t", false, false);
            const auto name = line.fromFirstOccurrenceOf("\t", false, false);
            std::cout << (folders + "\t" + name + "\t" + dictionary.tagsFor(name, folders).joinIntoString(", ")).toRawUTF8() << "\n";
        }
        return 0;
    }

    AnalysisOptions options;
    if (const int i = args.indexOf("--range-low"); i >= 0 && i + 1 < args.size())
        options.tempoRangeLow = args[i + 1].getDoubleValue();

    if (const int i = args.indexOf("--benchmark"); i >= 0 && i + 1 < args.size())
    {
        int jobs = 1;
        if (const int j = args.indexOf("--jobs"); j >= 0 && j + 1 < args.size())
            jobs = juce::jlimit(1, 64, args[j + 1].getIntValue());
        juce::File results;
        if (const int j = args.indexOf("--results"); j >= 0 && j + 1 < args.size())
            results = juce::File::getCurrentWorkingDirectory().getChildFile(args[j + 1]);
        return runBenchmark(juce::File::getCurrentWorkingDirectory().getChildFile(args[i + 1]), options, jobs, results);
    }

    if (const int i = args.indexOf("--pitch-track"); i >= 0 && i + 1 < args.size())
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const auto decoded = decodeSample(formats, juce::File::getCurrentWorkingDirectory().getChildFile(args[i + 1]), 30.0);
        std::vector<std::array<double, 4>> track;
        PitchOptions po;
        po.track = &track;
        const auto p = trackOneShotPitch(decoded.audio, decoded.sampleRate, po);
        for (const auto& f : track)
            std::cout << juce::String(f[0], 3) << "  " << juce::String(f[1], 2).paddedLeft(' ', 6) << "  " << juce::String(f[2], 2) << "  "
                      << juce::String(f[3], 4) << "\n";
        std::cout << "-> " << juce::String(p.midi, 2) << " conf " << juce::String(p.confidence, 2) << " cand " << juce::String(p.candidate, 2)
                  << " clar " << juce::String(p.clarity, 2) << " cov " << juce::String(p.coverage, 2) << " dom " << juce::String(p.dominance, 2)
                  << " harm " << juce::String(p.harmonicity, 2) << " low " << juce::String(p.lowShare, 2) << (p.polyphonic ? " poly" : "")
                  << (p.lower >= 0.0 ? " two notes " + juce::String(p.lower, 2) + " + " + juce::String(p.upper, 2) : juce::String()) << "\n";
        return 0;
    }

    if (const int i = args.indexOf("--pitch-bench"); i >= 0 && i + 1 < args.size())
    {
        int jobs = 1;
        if (const int j = args.indexOf("--jobs"); j >= 0 && j + 1 < args.size())
            jobs = juce::jlimit(1, 64, args[j + 1].getIntValue());
        juce::File results;
        if (const int j = args.indexOf("--results"); j >= 0 && j + 1 < args.size())
            results = juce::File::getCurrentWorkingDirectory().getChildFile(args[j + 1]);
        return runPitchBench(juce::File::getCurrentWorkingDirectory().getChildFile(args[i + 1]), jobs, results);
    }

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
              << "  --benchmark <labels.csv> [--range-low 88] [--jobs N] [--results out.csv]\n"
              << "  --pitch-bench <labels.csv> [--jobs N] [--results out.csv]\n"
              << "  --tag-names <names.tsv> [--dictionary tag-dictionary.json]\n";
    return 1;
}
