// The app's core without UI: the library database, the scanner and analysis pool, the players.

#include "TestSupport.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <nuvo/analysis/rk/KeyTypes.h>

#include "AppCore.h"
#include "core/LibraryDatabase.h"
#include "core/PlaybackEngine.h"
#include "core/Scanner.h"
#include "core/Session.h"

#include <sqlite3.h>

using namespace nuvocrate;

namespace
{
void writeWav(const juce::File& f, const juce::AudioBuffer<float>& audio, double rate)
{
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    std::unique_ptr<juce::OutputStream> stream(f.createOutputStream());
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions {}.withSampleRate(rate).withNumChannels(audio.getNumChannels())
                                                   .withBitsPerSample(24));
    writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
}

struct TempLibrary
{
    juce::TemporaryFile dir { "nc-core-test" };
    juce::File root, dbFile;
    LibraryDatabase db;

    TempLibrary()
    {
        root = dir.getFile().getChildFile("Samples");
        dbFile = dir.getFile().getChildFile("library.db");
        const double rate = 44100.0;
        writeWav(root.getChildFile("Drums/Loops/Drums_Rolling_124bpm_2bars.wav"), nctest::drumLoop(124.0, 2, rate), rate);
        writeWav(root.getChildFile("Drums/Loops/Drums_Tight_140bpm.wav"), nctest::drumLoop(140.0, 1, rate, 7), rate);
        writeWav(root.getChildFile("Keys/Keys_Am_120bpm.wav"), nctest::tonalLoop(9, true, 120.0, 2, rate), rate);
        writeWav(root.getChildFile("Keys/Keys_Eb_120bpm.wav"), nctest::tonalLoop(3, false, 120.0, 2, rate), rate);
        writeWav(root.getChildFile("Bass/Bass_Shot_C2.wav"), nctest::pitchedHit(36.0, 0.8, rate, 4.0), rate);
        writeWav(root.getChildFile("FX/Noise_Hit.wav"), nctest::noiseHit(0.5, rate), rate);
        root.getChildFile("readme.txt").replaceWithText("not a sample");
        db.open(dbFile);
    }
    ~TempLibrary()
    {
        db.close();
        dir.getFile().deleteRecursively();
    }

    void scan(Scanner& scanner) { CHECK_MSG(scanner.waitUntilIdle(60000), "scanner idle"); }

    SampleRow byName(const juce::String& name)
    {
        Filter f;
        f.limit = 1000;
        for (auto& r : db.query(f))
            if (r.name == name)
                return r;
        return {};
    }
};
} // namespace

TEST("library: scan, analyse and list a watched folder")
{
    TempLibrary lib;
    Scanner scanner(lib.db, 4);
    scanner.start();
    const auto rootId = scanner.addRoot(lib.root);
    CHECK(rootId > 0);
    lib.scan(scanner);
    CHECK(lib.db.countAll() == 6);
    CHECK(lib.db.countPending() == 0);

    const auto drums = lib.byName("Drums_Rolling_124bpm_2bars.wav");
    CHECK(drums.status == SampleStatus::ok);
    CHECK(drums.folder == "Drums/Loops");
    CHECK(drums.file.existsAsFile());
    CHECK_NEAR(drums.bpm, 124.0, 0.05);
    CHECK_NEAR(drums.bars, 2.0, 0.01);
    CHECK(drums.type == static_cast<int>(nuvo::analysis::SampleType::loop));

    const auto keys = lib.byName("Keys_Am_120bpm.wav");
    CHECK_MSG(keys.key == rk::keyIndex(9, true), keys.keyName);
    CHECK(keys.camelot == "8A");

    const auto bass = lib.byName("Bass_Shot_C2.wav");
    CHECK(bass.type == static_cast<int>(nuvo::analysis::SampleType::oneShot));
    CHECK_NEAR(bass.rootMidi, 36.0, 0.5);

    const auto roots = lib.db.roots();
    CHECK(roots.size() == 1 && roots[0].count == 6 && roots[0].online);

    // The detail carries the overview, features and auto tags.
    const auto d = lib.db.detail(drums.id);
    CHECK(d.has_value());
    if (d)
    {
        CHECK(d->format.startsWith("WAV"));
        CHECK(d->autoTags.contains("Drums"));
        int nz = 0;
        for (auto v : d->overview)
            nz += v > 0 ? 1 : 0;
        CHECK(nz > 100);
    }
    // ...and the waveform its colour.
    const auto w = lib.db.wave(drums.id);
    int coloured = 0;
    for (auto v : w.tone)
        coloured += v > 0 ? 1 : 0;
    CHECK(coloured > 100);
    CHECK(w.overview == d->overview);
    scanner.stop();
}

TEST("library: filters - text, type, tempo, key, bars, session fit, tags")
{
    TempLibrary lib;
    Scanner scanner(lib.db, 4);
    scanner.start();
    scanner.addRoot(lib.root);
    lib.scan(scanner);

    Filter f;
    f.text = "roll";
    CHECK(lib.db.query(f).size() == 1);
    f.text = "drums loops";
    CHECK(lib.db.query(f).size() == 2);
    f = {};
    f.type = 1;
    CHECK(lib.db.query(f).size() == 2); // one-shots
    f = {};
    f.bpmMin = 118.0;
    f.bpmMax = 126.0;
    CHECK(lib.db.query(f).size() == 3);
    f = {};
    f.key = rk::keyIndex(0, false); // C major also lists its relative, A minor
    const auto cMajor = lib.db.query(f);
    CHECK(cMajor.size() == 1 && cMajor[0].name == "Keys_Am_120bpm.wav");
    f = {};
    f.bars = { 2 };
    CHECK(lib.db.query(f).size() == 3);

    // Session in A minor (8A): fits = A minor itself, drums, noise (key-free), the C bass shot (C is in A minor);
    // not Eb major (5B).
    f = {};
    f.fitsSession = true;
    f.sessionKey = rk::keyIndex(9, true);
    juce::StringArray names;
    for (auto& r : lib.db.query(f))
        names.add(r.name);
    CHECK_MSG(names.contains("Keys_Am_120bpm.wav") && names.contains("Drums_Tight_140bpm.wav") && names.contains("Bass_Shot_C2.wav"),
              names.joinIntoString(", "));
    CHECK_MSG(! names.contains("Keys_Eb_120bpm.wav"), names.joinIntoString(", "));

    // User tags, and searching by them.
    const auto bass = lib.byName("Bass_Shot_C2.wav");
    lib.db.addTag(bass.id, "Reese");
    f = {};
    f.text = "reese";
    CHECK(lib.db.query(f).size() == 1);
    f = {};
    f.tags.add("Reese");
    CHECK(lib.db.query(f).size() == 1);
    lib.db.removeTag(bass.id, "Reese");
    CHECK(lib.db.query(f).empty());

    // Sorting.
    f = {};
    f.sortColumn = "bpm";
    f.sortAscending = false;
    f.type = 2;
    const auto loops = lib.db.query(f);
    CHECK(loops.size() == 4 && loops.front().name == "Drums_Tight_140bpm.wav");

    // Filters survive a round trip (smart collections).
    Filter g;
    g.text = "kick";
    g.bpmMin = 120;
    g.bars = { 1, 4 };
    g.tags.add("Dark");
    const auto back = Filter::fromVar(juce::JSON::parse(juce::JSON::toString(g.toVar())));
    CHECK(back.text == "kick" && back.bpmMin == 120.0 && back.bars.size() == 2 && back.tags[0] == "Dark");
    scanner.stop();
}

TEST("library: user data, pins, collections, missing files kept")
{
    TempLibrary lib;
    Scanner scanner(lib.db, 2);
    scanner.start();
    scanner.addRoot(lib.root);
    lib.scan(scanner);

    auto eb = lib.byName("Keys_Eb_120bpm.wav");
    lib.db.setRating(eb.id, 4);
    lib.db.setFavourite(eb.id, true);
    lib.db.notePlayed(eb.id);
    Filter fav;
    fav.source = Filter::Source::favourites;
    CHECK(lib.db.query(fav).size() == 1);
    Filter recent;
    recent.source = Filter::Source::recent;
    CHECK(lib.db.query(recent).size() == 1);

    // Pinning the key moves its session fit.
    lib.db.pinKey(eb.id, rk::keyIndex(9, true));
    Filter fits;
    fits.fitsSession = true;
    fits.sessionKey = rk::keyIndex(9, true);
    bool found = false;
    for (auto& r : lib.db.query(fits))
        found = found || r.id == eb.id;
    CHECK(found);
    CHECK(lib.byName("Keys_Eb_120bpm.wav").camelot == "8A");
    lib.db.pinKey(eb.id, -1);
    CHECK(lib.byName("Keys_Eb_120bpm.wav").camelot == "5B");
    lib.db.pinBpm(eb.id, 60.0);
    CHECK_NEAR(lib.byName("Keys_Eb_120bpm.wav").bpm, 60.0, 1e-9);

    const auto c = lib.db.createCollection("Set 1", 0xff8a7cff);
    lib.db.addToCollection(c, eb.id);
    Filter inC;
    inC.source = Filter::Source::collection;
    inC.sourceId = c;
    CHECK(lib.db.query(inC).size() == 1);
    CHECK(lib.db.collections().size() == 1 && lib.db.collections()[0].count == 1);

    // The file goes away: kept, marked missing, its rating intact; it comes back: listed again.
    const auto file = eb.file;
    const auto moved = file.getSiblingFile("moved.tmp");
    CHECK(file.moveFileTo(moved));
    scanner.rescanNow();
    lib.scan(scanner);
    CHECK(lib.db.countAll() == 5);
    CHECK(moved.moveFileTo(file));
    scanner.rescanNow();
    lib.scan(scanner);
    CHECK(lib.db.countAll() == 6);
    const auto back = lib.byName("Keys_Eb_120bpm.wav");
    CHECK(back.rating == 4 && back.favourite);
    CHECK(lib.db.query(inC).size() == 1);

    // A copy is a duplicate.
    CHECK(file.copyFileTo(file.getSiblingFile("Keys_Eb_copy.wav")));
    scanner.rescanNow();
    lib.scan(scanner);
    const auto groups = lib.db.duplicateGroups();
    CHECK(groups.size() == 1 && groups[0].size() == 2);

    // Similar: the other drum loop is nearer a drum loop than the keys are.
    const auto drums = lib.byName("Drums_Rolling_124bpm_2bars.wav");
    const auto near = lib.db.similarTo(drums.id, 10);
    CHECK(! near.empty());
    if (! near.empty())
    {
        const auto first = lib.db.row(near[0].first);
        CHECK_MSG(first && first->name.startsWith("Drums"), first ? first->name : juce::String("none"));
    }

    const auto json = lib.dir.getFile().getChildFile("export.json");
    CHECK(lib.db.exportJson(json));
    CHECK(juce::JSON::parse(json).getArray() != nullptr && juce::JSON::parse(json).getArray()->size() == 7);

    // Removing the root forgets its samples (and not the files).
    lib.db.removeRoot(lib.db.roots()[0].id);
    CHECK(lib.db.countAll() == 0);
    CHECK(file.existsAsFile());
    scanner.stop();
}

TEST("library: reopening keeps everything")
{
    TempLibrary lib;
    {
        Scanner scanner(lib.db, 2);
        scanner.start();
        scanner.addRoot(lib.root);
        lib.scan(scanner);
        lib.db.setRating(lib.byName("Noise_Hit.wav").id, 5);
    }
    lib.db.close();
    CHECK(lib.db.open(lib.dbFile));
    CHECK(lib.db.countAll() == 6);
    CHECK(lib.byName("Noise_Hit.wav").rating == 5);
}

TEST("library: a version 4 library gains the two-note columns, and keeps its rows")
{
    TempLibrary lib;
    {
        Scanner scanner(lib.db, 2);
        scanner.start();
        scanner.addRoot(lib.root);
        lib.scan(scanner);
        lib.db.setRating(lib.byName("Noise_Hit.wav").id, 4);
    }
    lib.db.close();
    sqlite3* raw = nullptr;
    CHECK(sqlite3_open(lib.dbFile.getFullPathName().toRawUTF8(), &raw) == SQLITE_OK);
    CHECK(sqlite3_exec(raw, "ALTER TABLE samples DROP COLUMN lower_midi; ALTER TABLE samples DROP COLUMN upper_midi; PRAGMA user_version=4;",
                       nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(raw);
    CHECK(lib.db.open(lib.dbFile));
    CHECK(lib.db.countAll() == 6);
    const auto row = lib.byName("Noise_Hit.wav");
    CHECK(row.rating == 4 && row.lowerMidi == -1.0 && row.upperMidi == -1.0);
}

// ---- Players ---------------------------------------------------------------------------------------------------------
namespace
{
// A one-bar click loop: an impulse on every beat.
std::shared_ptr<SourceAudio> clickLoop(double bpm, double rate)
{
    auto s = std::make_shared<SourceAudio>();
    const int spb = static_cast<int>(std::lround(rate * 60.0 / bpm));
    s->audio.setSize(2, spb * 4);
    s->audio.clear();
    for (int b = 0; b < 4; ++b)
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 32; ++i)
                s->audio.setSample(c, b * spb + i, (b == 0 ? 0.9f : 0.5f) * (1.0f - i / 32.0f));
    s->rate = rate;
    s->bpm = bpm;
    s->beats = 4;
    s->type = 2;
    s->kind = 1;
    return s;
}

std::vector<int> peaks(const std::vector<float>& x, float threshold, int minGap)
{
    std::vector<int> out;
    for (int i = 0; i < static_cast<int>(x.size()); ++i)
        if (std::abs(x[static_cast<std::size_t>(i)]) > threshold && (out.empty() || i - out.back() > minGap))
            out.push_back(i);
    return out;
}

std::vector<float> renderSpan(PlaybackEngine& e, bool playing, double startBeat, double bpm, double rate, int frames, int block = 256)
{
    std::vector<float> mix;
    std::array<std::vector<float>, 10> ch;
    for (auto& c : ch)
        c.assign(static_cast<std::size_t>(block), 0.0f);
    for (int done = 0; done < frames; done += block)
    {
        std::array<float*, 10> p {};
        for (int c = 0; c < 10; ++c)
        {
            std::fill(ch[static_cast<std::size_t>(c)].begin(), ch[static_cast<std::size_t>(c)].end(), 0.0f);
            p[static_cast<std::size_t>(c)] = ch[static_cast<std::size_t>(c)].data();
        }
        ClockSegment seg;
        seg.hostPlaying = playing;
        seg.bpm = bpm;
        seg.outputRate = rate;
        seg.beatsPerFrame = bpm / 60.0 / rate;
        seg.beat = startBeat + done * seg.beatsPerFrame;
        e.render(seg, p.data(), block, true, false);
        mix.insert(mix.end(), ch[0].begin(), ch[0].end());
    }
    return mix;
}
} // namespace

TEST("players: a loop starts on the next bar and plays on the beat grid at another tempo")
{
    PlaybackEngine e;
    PlaybackEngine::Target t;
    t.bpm = 100.0;
    t.rate = 48000.0;
    e.setTarget(t);
    e.load(0, clickLoop(120.0, 44100.0));
    CHECK(e.waitForRenders(10000));
    // Host playing from beat 1.5: the voice waits for beat 4 (the next bar), then clicks every beat at 100 BPM.
    const double spb = 48000.0 * 60.0 / 100.0;
    const auto out = renderSpan(e, true, 1.5, 100.0, 48000.0, static_cast<int>(spb * 7));
    const auto p = peaks(out, 0.2f, static_cast<int>(spb / 2));
    CHECK_MSG(p.size() >= 3, juce::String(static_cast<int>(p.size())));
    if (p.size() >= 3)
    {
        CHECK_NEAR(p[0], 2.5 * spb, 48.0); // beat 4 is 2.5 beats after 1.5
        CHECK_NEAR(p[1] - p[0], spb, 48.0);
        CHECK_NEAR(p[2] - p[1], spb, 48.0);
    }
}

TEST("players: quantise off starts at once; layers go to their own outputs; mute and solo")
{
    PlaybackEngine e;
    PlaybackEngine::Target t;
    t.bpm = 120.0;
    t.rate = 44100.0;
    e.setTarget(t);
    e.setQuantise(Quantise::off);
    e.load(1, clickLoop(120.0, 44100.0));
    e.load(2, clickLoop(120.0, 44100.0));
    CHECK(e.waitForRenders(10000));

    std::array<std::vector<float>, 10> ch;
    for (auto& c : ch)
        c.assign(512, 0.0f);
    std::array<float*, 10> p {};
    for (int c = 0; c < 10; ++c)
        p[static_cast<std::size_t>(c)] = ch[static_cast<std::size_t>(c)].data();
    ClockSegment seg;
    seg.hostPlaying = true;
    seg.outputRate = 44100.0;
    seg.beatsPerFrame = 120.0 / 60.0 / 44100.0;
    seg.beat = 2.0;
    e.render(seg, p.data(), 512, true, false);
    float a = 0, b = 0, c = 0;
    for (int i = 0; i < 512; ++i)
    {
        a = std::max(a, std::abs(ch[2][static_cast<std::size_t>(i)]));
        b = std::max(b, std::abs(ch[4][static_cast<std::size_t>(i)]));
        c = std::max(c, std::abs(ch[6][static_cast<std::size_t>(i)]));
    }
    CHECK(a > 0.2f && b > 0.2f && c == 0.0f);

    auto s2 = e.settings(2);
    s2.solo = true;
    e.setSettings(2, s2);
    for (auto& x : ch)
        std::fill(x.begin(), x.end(), 0.0f);
    seg.beat = 3.0;
    e.render(seg, p.data(), 512, true, false);
    a = b = 0;
    for (int i = 0; i < 512; ++i)
    {
        a = std::max(a, std::abs(ch[2][static_cast<std::size_t>(i)]));
        b = std::max(b, std::abs(ch[4][static_cast<std::size_t>(i)]));
    }
    CHECK(a == 0.0f && b > 0.2f);
}

TEST("players: key matching shifts only what does not fit")
{
    SourceAudio s;
    s.key = rk::keyIndex(9, true); // A minor, 8A
    CHECK(PlaybackEngine::keyShiftFor(s, rk::keyIndex(9, true)) == 0);
    CHECK(PlaybackEngine::keyShiftFor(s, rk::keyIndex(0, false)) == 0); // C major, 8B: relative
    // A neighbour on the wheel is not a fit: the sample goes to the key itself (or its relative).
    CHECK(PlaybackEngine::keyShiftFor(s, rk::keyIndex(4, true)) == -5);  // E minor, 9A
    CHECK(PlaybackEngine::keyShiftFor(s, rk::keyIndex(2, true)) == 5);   // D minor, 7A
    CHECK(PlaybackEngine::keyShiftFor(s, rk::keyIndex(1, true)) == 4);   // Db minor, 12A (not -1 to Ab minor, 1A)
    CHECK(PlaybackEngine::keyShiftFor(s, rk::keyIndex(11, true)) == 2);  // B minor
    CHECK(PlaybackEngine::keyShiftFor(s, rk::keyIndex(1, false)) == 1);  // Db major: to its relative, Bb minor
    CHECK(PlaybackEngine::keyShiftFor(s, rk::keyIndex(7, false)) == -5); // G major, 9B: to E minor
    s.kind = 1; // drums never shift
    CHECK(PlaybackEngine::keyShiftFor(s, rk::keyIndex(11, true)) == 0);
    SourceAudio shot;
    shot.rootMidi = 36.0; // C
    CHECK(PlaybackEngine::keyShiftFor(shot, rk::keyIndex(9, true)) == 0);
    CHECK(PlaybackEngine::keyShiftFor(shot, rk::keyIndex(2, false)) != 0); // C is not in D major
}

TEST("players: DRAG renders a loop cycle at the session tempo")
{
    PlaybackEngine e;
    PlaybackEngine::Target t;
    t.bpm = 150.0;
    t.rate = 48000.0;
    e.setTarget(t);
    e.load(0, clickLoop(120.0, 44100.0), false);
    juce::TemporaryFile tmp(".wav");
    CHECK(e.renderVoiceToFile(0, tmp.getFile()));
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(tmp.getFile()));
    CHECK(r != nullptr);
    if (r != nullptr)
    {
        CHECK_NEAR(r->sampleRate, 48000.0, 0.1);
        CHECK_NEAR(static_cast<double>(r->lengthInSamples), 4 * 48000.0 * 60.0 / 150.0, 2.0);
    }
}

TEST("session: settings round trip")
{
    Settings s;
    s.bpm = 133.0;
    s.key = 5;
    s.quantise = 1;
    s.dragFolder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("x");
    const auto back = Settings::fromVar(juce::JSON::parse(juce::JSON::toString(s.toVar())));
    CHECK(back.bpm == 133.0 && back.key == 5 && back.quantise == 1 && back.dragFolder == s.dragFolder);
}

TEST("library: smart collections fill themselves and narrow with the find bar")
{
    TempLibrary lib;
    Scanner scanner(lib.db, 4);
    scanner.start();
    scanner.addRoot(lib.root);
    lib.scan(scanner);
    Filter saved;
    saved.type = 2; // loops
    const auto id = lib.db.createCollection("All loops", 0xff1da8ffu, juce::JSON::toString(saved.toVar(), true));
    Filter f;
    f.source = Filter::Source::collection;
    f.sourceId = id;
    CHECK(lib.db.query(f).size() == 4);
    f.text = "drums";
    CHECK(lib.db.query(f).size() == 2);
    const auto cols = lib.db.collections();
    CHECK(cols.size() == 1 && cols[0].count == 4 && cols[0].smartQuery.isNotEmpty());
    // A new loop that matches joins by itself.
    writeWav(lib.root.getChildFile("Drums/Loops/Drums_New_130bpm.wav"), nctest::drumLoop(130.0, 1, 44100.0, 9), 44100.0);
    scanner.rescanNow();
    lib.scan(scanner);
    f.text = {};
    CHECK(lib.db.query(f).size() == 5);
    // RESCAN NOW reports what it found.
    const auto rep = scanner.lastReport();
    CHECK(rep.done && rep.folders == 1 && rep.added == 1 && rep.changed == 0 && rep.missing == 0 && rep.offline.isEmpty());
    lib.root.getChildFile("Drums/Loops/Drums_New_130bpm.wav").deleteFile();
    scanner.rescanNow();
    lib.scan(scanner);
    const auto rep2 = scanner.lastReport();
    CHECK(rep2.added == 0 && rep2.missing == 1 && rep2.files == rep.files - 1);
    scanner.stop();
}

TEST("library: 100,000 samples filter in under 50 ms a keystroke")
{
    juce::TemporaryFile dir("nc-perf");
    const auto folder = dir.getFile().getChildFile("Samples");
    folder.createDirectory();
    LibraryDatabase db;
    CHECK(db.open(dir.getFile().getChildFile("library.db")));
    const auto rootId = db.addRoot(folder);
    const auto base = db.locate(folder);
    CHECK(base.has_value());
    if (! base)
        return;
    const char* kinds[] = { "Kick", "Snare", "Hats", "Bass", "Pad", "Lead", "Keys", "Vocal", "FX", "Perc" };
    const char* moods[] = { "Dark", "Rolling", "Warm", "Bright", "Dusty", "Deep", "Acid", "Lush" };
    juce::Random rnd(42);
    constexpr int total = 100000;
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    std::vector<LibraryDatabase::AnalysisResult> batch;
    db.transaction([&] {
        for (int i = 0; i < total; ++i)
        {
            const juce::String kind = kinds[i % 10];
            const bool loop = i % 3 != 0;
            const double bpm = loop ? 80 + rnd.nextInt(100) : 0.0;
            const auto folderName = juce::String("Pack ") + juce::String(i / 500) + "/" + kind;
            const auto name = kind + "_" + moods[(i / 10) % 8] + "_" + juce::String(i) + (loop ? "_" + juce::String(juce::roundToInt(bpm)) + "bpm" : juce::String()) + ".wav";
            const auto rel = (base->relPath.isEmpty() || base->relPath == "." ? juce::String() : base->relPath + "/") + folderName + "/" + name;
            const auto id = db.upsertFile(rootId, { base->volumeId, rel }, folderName, name, 100000 + i, 1, true);
            LibraryDatabase::AnalysisResult r;
            r.id = id;
            r.info.ok = true;
            r.info.type = loop ? nuvo::analysis::SampleType::loop : nuvo::analysis::SampleType::oneShot;
            r.info.kind = i % 10 < 3 || i % 10 == 9 ? nuvo::analysis::SampleKind::drums : nuvo::analysis::SampleKind::tonal;
            r.info.bpm = bpm;
            r.info.bars = loop ? 1 << rnd.nextInt(4) : 0;
            r.info.durationSeconds = loop ? r.info.bars * 4 * 60 / bpm : 0.5;
            if (r.info.kind == nuvo::analysis::SampleKind::tonal)
            {
                r.info.key = rnd.nextInt(24);
                r.info.camelot = rk::camelotCode(r.info.key);
                r.info.keyName = rk::keyLongName(r.info.key);
            }
            r.info.energyRaw = rnd.nextDouble();
            r.info.hints = nuvo::analysis::parseHints(name, folderName);
            r.format = "WAV 24-bit";
            r.hash = juce::String::toHexString(i);
            batch.push_back(std::move(r));
            if (batch.size() == 2000)
            {
                db.storeAnalyses(batch);
                batch.clear();
            }
        }
        db.storeAnalyses(batch);
    });
    std::cout << "  built 100k rows in " << juce::roundToInt((juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0) << " s\n";
    CHECK(db.countAll() == total);

    const auto timeQuery = [&db](const char* what, Filter f) {
        // What the browser does per keystroke: every matching id, then the rows on screen.
        f.limit = 500000;
        const auto keystroke = [&] {
            const auto ids = db.queryIds(f);
            const auto n = std::min<std::size_t>(64, ids.size());
            const auto screen = db.rows(std::vector<juce::int64>(ids.begin(), ids.begin() + static_cast<std::ptrdiff_t>(n)));
            return std::make_pair(ids.size(), screen.size());
        };
        keystroke(); // warm (caches)
        // The median of five, so one stall of a shared machine (CI) isn't read as the query's cost.
        std::vector<double> times;
        std::pair<std::size_t, std::size_t> result;
        for (int k = 0; k < 5; ++k)
        {
            const auto start = juce::Time::getMillisecondCounterHiRes();
            result = keystroke();
            times.push_back(juce::Time::getMillisecondCounterHiRes() - start);
        }
        std::sort(times.begin(), times.end());
        const double ms = times[2];
        const auto [count, shown] = result;
        std::cout << "  " << what << ": " << count << " matches, " << shown << " rows loaded, " << juce::String(ms, 1) << " ms\n";
        CHECK_MSG(ms < 50.0, juce::String(what) + " took " + juce::String(ms, 1) + " ms");
        CHECK(shown == std::min<std::size_t>(64, count));
        return count;
    };
    Filter f;
    f.text = "k";
    timeQuery("typing 'k'", f);
    f.text = "kick";
    CHECK(timeQuery("'kick'", f) > 0);
    f.text = "kick dark";
    CHECK(timeQuery("'kick dark'", f) > 0);
    f = {};
    f.type = 2;
    f.bpmMin = 120;
    f.bpmMax = 130;
    CHECK(timeQuery("loops 120-130", f) > 0);
    f.fitsSession = true;
    f.sessionKey = rk::keyIndex(9, true);
    CHECK(timeQuery("+ fits A minor", f) > 0);
    f = {};
    f.tags.add("Bass");
    f.sortColumn = "bpm";
    CHECK(timeQuery("tag Bass, by tempo", f) > 0);
    f = {};
    f.sortColumn = "name";
    timeQuery("everything, by name", f);
}

TEST("players: what the DAW hears is clean (sine through the player, off the sample grid)")
{
    const auto sineLoop = [](double freq, double rate, double bpm = 120.0) {
        auto s = std::make_shared<SourceAudio>();
        const int n = static_cast<int>(std::lround(4.0 * 60.0 / bpm * rate)); // 4 beats, a whole number of samples
        const double cycles = std::round(freq * n / rate);                      // seamless at the loop point, as a real loop is
        s->audio.setSize(2, n);
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < 2; ++c)
                s->audio.setSample(c, i, 0.5f * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * cycles * i / n)));
        s->rate = rate;
        s->bpm = bpm;
        s->beats = 4.0;
        s->type = 2;
        s->kind = 2;
        return s;
    };
    const auto snr = [](const std::vector<float>& x, double rate, double freq) {
        const int from = static_cast<int>(x.size() / 4), to = static_cast<int>(3 * x.size() / 4);
        double ss = 0, sc = 0, cc = 0, xs = 0, xc = 0;
        for (int i = from; i < to; ++i)
        {
            const double w = 2.0 * juce::MathConstants<double>::pi * freq * i / rate, s = std::sin(w), c = std::cos(w);
            ss += s * s; sc += s * c; cc += c * c; xs += x[static_cast<std::size_t>(i)] * s; xc += x[static_cast<std::size_t>(i)] * c;
        }
        const double det = ss * cc - sc * sc, a = (xs * cc - xc * sc) / det, b = (xc * ss - xs * sc) / det;
        double sig = 0, err = 0;
        for (int i = from; i < to; ++i)
        {
            const double w = 2.0 * juce::MathConstants<double>::pi * freq * i / rate, fit = a * std::sin(w) + b * std::cos(w);
            sig += fit * fit;
            err += (x[static_cast<std::size_t>(i)] - fit) * (x[static_cast<std::size_t>(i)] - fit);
        }
        return std::make_pair(10.0 * std::log10(sig / std::max(err, 1e-30)), 10.0 * std::log10(sig / (to - from) / 0.125));
    };
    for (const double freq : { 1000.0, 15000.0 })
        for (const double rate : { 44100.0, 48000.0 })
        {
            PlaybackEngine e;
            PlaybackEngine::Target t;
            t.bpm = 120.0;
            t.rate = rate;
            e.setTarget(t);
            e.setQuantise(Quantise::off);
            e.load(0, sineLoop(freq, 44100.0), true);
            CHECK(e.waitForRenders(10000));
            const auto out = renderSpan(e, true, 0.3137, 120.0, rate, static_cast<int>(rate * 2));
            const auto [s, level] = snr(out, rate, freq);
            std::cout << "  " << freq << " Hz, 44.1k file at " << rate << ": " << juce::String(s, 1) << " dB clean, level "
                      << juce::String(level, 2) << " dB\n";
            CHECK_MSG(s > 60.0, juce::String(s, 1));
            CHECK_MSG(std::abs(level) < 0.5, juce::String(level, 2));
        }
    // Started on the bar at 128 BPM, where a beat is not a whole number of samples (20671.875 at 44.1 kHz).
    for (const double freq : { 1000.0, 15000.0 })
    {
        PlaybackEngine e;
        PlaybackEngine::Target t;
        t.bpm = 128.0;
        t.rate = 44100.0;
        e.setTarget(t);
        e.setQuantise(Quantise::bar);
        e.load(0, sineLoop(freq, 44100.0, 128.0), true);
        CHECK(e.waitForRenders(10000));
        const auto all = renderSpan(e, true, 3.3137, 128.0, 44100.0, static_cast<int>(44100 * 3));
        const std::vector<float> out(all.begin() + 20000, all.end()); // from the bar on
        const double heard = std::round(freq * 82688.0 / 44100.0) / (4.0 * 60.0 / 128.0); // its cycles over 4 beats of host time
        const auto [s, level] = snr(out, 44100.0, heard);
        std::cout << "  " << freq << " Hz, bar start at 128 BPM: " << juce::String(s, 1) << " dB clean, level " << juce::String(level, 2) << " dB" << std::endl;
        CHECK_MSG(s > 60.0, juce::String(s, 1));
        CHECK_MSG(std::abs(level) < 0.5, juce::String(level, 2));
    }
}

TEST("library: duplicates are byte-identical files only, and leave the list when resolved")
{
    TempLibrary lib;
    const double rate = 44100.0;
    // Two different vocal loops of the same length that start and end in a second of silence (identical first and
    // last 64 KB), and an exact copy of the first.
    const auto phrase = [rate](double freq) {
        juce::AudioBuffer<float> b(2, static_cast<int>(4.0 * rate));
        b.clear();
        for (int i = static_cast<int>(rate); i < static_cast<int>(3.0 * rate); ++i)
            for (int c = 0; c < 2; ++c)
                b.setSample(c, i, 0.4f * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * freq * i / rate)));
        return b;
    };
    const auto dir = lib.root.getChildFile("Vocals");
    dir.createDirectory();
    writeWav(dir.getChildFile("Vox_Phrase_01_120bpm.wav"), phrase(440.0), rate);
    writeWav(dir.getChildFile("Vox_Phrase_02_120bpm.wav"), phrase(523.25), rate);
    dir.getChildFile("Vox_Phrase_01_120bpm.wav").copyFileTo(dir.getChildFile("Vox_Phrase_01_120bpm copy.wav"));

    Scanner scanner(lib.db, 4);
    scanner.start();
    scanner.addRoot(lib.root);
    lib.scan(scanner);
    Filter f;
    f.source = Filter::Source::duplicates;
    f.limit = 1000;
    auto dupes = lib.db.query(f);
    juce::StringArray names;
    for (const auto& r : dupes)
        names.add(r.name);
    CHECK_MSG(dupes.size() == 2 && names.contains("Vox_Phrase_01_120bpm.wav") && names.contains("Vox_Phrase_01_120bpm copy.wav"),
              names.joinIntoString(", "));

    // Resolved in Explorer: the copy is deleted. The next scan drops the group.
    dir.getChildFile("Vox_Phrase_01_120bpm copy.wav").deleteFile();
    scanner.rescanNow();
    lib.scan(scanner);
    CHECK(lib.db.query(f).empty());
    scanner.stop();
}

TEST("library: a moved or renamed file keeps its tags, rating, collections and readings")
{
    TempLibrary lib;
    Scanner scanner(lib.db, 2);
    scanner.start();
    scanner.addRoot(lib.root);
    lib.scan(scanner);
    CHECK(lib.db.countAll() == 6);

    auto keys = lib.byName("Keys_Eb_120bpm.wav");
    lib.db.setRating(keys.id, 5);
    lib.db.setFavourite(keys.id, true);
    lib.db.addTag(keys.id, "Warm");
    lib.db.pinBpm(keys.id, 60.0);
    const auto set = lib.db.createCollection("Set", 0xff8a7cff);
    lib.db.addToCollection(set, keys.id);
    const auto noise = lib.byName("Noise_Hit.wav");
    lib.db.setRating(noise.id, 3);

    // A rename in place, whose name reads the same (no tempo, key or tag in the new word): kept as it was, not
    // analysed again.
    const int analysedBefore = scanner.progress().analysedThisSession;
    CHECK(noise.file.moveFileTo(noise.file.getSiblingFile("Noise_Hit_old.wav")));
    scanner.rescanNow();
    lib.scan(scanner);
    auto rep = scanner.lastReport();
    CHECK_MSG(rep.moved == 1 && rep.added == 0 && rep.missing == 0,
              "moved " + juce::String(rep.moved) + ", added " + juce::String(rep.added) + ", missing " + juce::String(rep.missing));
    const auto renamed = lib.byName("Noise_Hit_old.wav");
    CHECK(renamed.id == noise.id && renamed.rating == 3 && renamed.status == SampleStatus::ok);
    CHECK(lib.byName("Noise_Hit.wav").id == 0);
    CHECK(scanner.progress().analysedThisSession == analysedBefore);
    CHECK(lib.db.countAll() == 6);

    // A pack moved to another folder: the same row at the new path, with everything on it.
    const auto dest = lib.root.getChildFile("Moved Pack/Keys_Eb_120bpm.wav");
    dest.getParentDirectory().createDirectory();
    CHECK(keys.file.moveFileTo(dest));
    scanner.rescanNow();
    lib.scan(scanner);
    rep = scanner.lastReport();
    CHECK(rep.moved == 1 && rep.added == 0 && rep.missing == 0);
    const auto moved = lib.byName("Keys_Eb_120bpm.wav");
    CHECK(moved.id == keys.id);
    CHECK(moved.folder == "Moved Pack");
    CHECK(moved.file == dest);
    CHECK(moved.rating == 5 && moved.favourite);
    CHECK(moved.status == SampleStatus::ok);
    CHECK_NEAR(moved.bpm, 60.0, 1e-9); // the pin
    const auto d = lib.db.detail(moved.id);
    CHECK(d && d->userTags.contains("Warm") && d->collections.size() == 1);
    CHECK(lib.db.countAll() == 6);
    // Found by its new folder's name in search, and no longer by the old one's row.
    Filter f;
    f.text = "Moved";
    const auto hits = lib.db.query(f);
    CHECK(hits.size() == 1 && hits[0].id == keys.id);

    // A copy while the original is still there is a new sample, not a move.
    CHECK(dest.copyFileTo(lib.root.getChildFile("Keys/Keys_Eb_120bpm.wav")));
    scanner.rescanNow();
    lib.scan(scanner);
    CHECK(scanner.lastReport().moved == 0);
    CHECK(lib.db.countAll() == 7);

    // Different content of the same size and name is not taken for the missing file.
    const auto bass = lib.byName("Bass_Shot_C2.wav");
    lib.db.setRating(bass.id, 2);
    juce::MemoryBlock bytes;
    CHECK(bass.file.loadFileAsData(bytes));
    CHECK(bass.file.deleteFile());
    static_cast<char*>(bytes.getData())[bytes.getSize() - 1] ^= 0x55; // last sample byte changed
    const auto other = lib.root.getChildFile("Other/Bass_Shot_C2.wav");
    other.getParentDirectory().createDirectory();
    CHECK(other.replaceWithData(bytes.getData(), bytes.getSize()));
    scanner.rescanNow();
    lib.scan(scanner);
    CHECK(scanner.lastReport().moved == 0);
    CHECK(lib.byName("Bass_Shot_C2.wav").id != bass.id);
    scanner.stop();
}

TEST("players: a one-shot starts at its first sound; every sample gets a level-match gain")
{
    juce::TemporaryFile dir("nc-load-test");
    const double rate = 48000.0;
    const auto hit = nctest::noiseHit(0.3, rate);
    juce::AudioBuffer<float> padded(1, hit.getNumSamples() + 9600); // 200 ms of silence first
    padded.clear();
    padded.copyFrom(0, 9600, hit, 0, 0, hit.getNumSamples());
    const auto file = dir.getFile().getChildFile("Hit.wav");
    writeWav(file, padded, rate);

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    SampleRow row;
    row.id = 1;
    row.file = file;
    row.type = static_cast<int>(nuvo::analysis::SampleType::oneShot);
    const auto trimmed = loadSource(fm, row, true);
    const auto whole = loadSource(fm, row, false);
    CHECK(trimmed != nullptr && whole != nullptr);
    if (trimmed && whole)
    {
        CHECK(whole->audio.getNumSamples() == padded.getNumSamples() && whole->headFraction == 0.0);
        CHECK_NEAR(padded.getNumSamples() - trimmed->audio.getNumSamples(), 9600 - 48, 2);
        CHECK_NEAR(trimmed->headFraction, (9600.0 - 48.0) / padded.getNumSamples(), 1e-4);
        CHECK(std::abs(trimmed->audio.getSample(0, 0)) < 1e-6f); // the fade in starts from silence
        CHECK(trimmed->levelGain > 0.0f && trimmed->levelGain != 1.0f);
    }
    // A loop keeps its start: it is placed on the bar.
    row.type = static_cast<int>(nuvo::analysis::SampleType::loop);
    row.bpm = 120.0;
    row.bars = 1.0;
    const auto loop = loadSource(fm, row, true);
    CHECK(loop != nullptr && loop->audio.getNumSamples() == padded.getNumSamples() && loop->headFraction == 0.0);
    dir.getFile().deleteRecursively();
}

TEST("players: LEVEL MATCH scales what plays, and leaves the preview's DRAG at the file's level")
{
    PlaybackEngine engine;
    PlaybackEngine::Target t;
    t.rate = 48000.0;
    t.sessionKey = -1;
    engine.setTarget(t);
    engine.setQuantise(Quantise::off);
    auto src = std::make_shared<SourceAudio>();
    src->audio = nctest::noiseHit(0.5, 48000.0);
    src->audio.setSize(2, src->audio.getNumSamples(), true);
    src->audio.copyFrom(1, 0, src->audio, 0, 0, src->audio.getNumSamples());
    src->rate = 48000.0;
    src->levelGain = 0.25f;
    engine.load(0, src, true);
    CHECK(engine.waitForRenders(5000));

    const auto peakOf = [&](bool match) {
        engine.setLevelMatch(match);
        engine.start(0);
        std::vector<float> buf(10 * 4800, 0.0f);
        std::array<float*, 10> out {};
        for (int c = 0; c < 10; ++c)
            out[static_cast<std::size_t>(c)] = buf.data() + c * 4800;
        ClockSegment seg;
        seg.beatsPerFrame = 120.0 / 60.0 / 48000.0;
        seg.outputRate = 48000.0;
        engine.render(seg, out.data(), 4800, true, false);
        float peak = 0.0f;
        for (int i = 0; i < 4800; ++i)
            peak = std::max(peak, std::abs(out[0][i]));
        return peak;
    };
    const float plain = peakOf(false), matched = peakOf(true);
    CHECK(plain > 0.1f);
    CHECK_NEAR(matched / plain, 0.25, 0.01);

    juce::TemporaryFile wav(".wav");
    CHECK(engine.renderVoiceToFile(0, wav.getFile()));
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(wav.getFile()));
    CHECK(reader != nullptr);
    if (reader)
    {
        juce::AudioBuffer<float> back(2, static_cast<int>(reader->lengthInSamples));
        reader->read(&back, 0, back.getNumSamples(), 0, true, true);
        CHECK_NEAR(back.getMagnitude(0, 0, back.getNumSamples()), src->audio.getMagnitude(0, 0, src->audio.getNumSamples()), 0.01);
    }
}

TEST("library: auto tags come with the scan, before analysis; hide, remove, rename, delete")
{
    TempLibrary lib;
    const auto rootId = lib.db.addRoot(lib.root);
    const auto locFor = [&](const juce::String& rel) { return *lib.db.locate(lib.root.getChildFile(rel)); };
    const auto a = lib.db.upsertFile(rootId, locFor("Drums/Loops/Drum_Loop_No_Kick_124.wav"), "Drums/Loops", "Drum_Loop_No_Kick_124.wav", 10, 1, true);
    const auto b = lib.db.upsertFile(rootId, locFor("Drums/Hats/Closed_Hat_01.wav"), "Drums/Hats", "Closed_Hat_01.wav", 10, 1, true);
    auto da = lib.db.detail(a);
    CHECK(da && da->row.status == SampleStatus::pending);
    CHECK(da && da->autoTags.contains("Drums") && ! da->autoTags.contains("Kick"));

    // Searchable by tag and by text at once.
    Filter f;
    f.tags.add("Hats");
    CHECK(lib.db.queryIds(f).size() == 1);
    Filter ft;
    ft.text = "hats";
    CHECK(lib.db.queryIds(ft).size() == 1);

    // Hidden on one sample: gone from it, kept off when the names are read again, and given back.
    lib.db.hideTag(a, "Drums");
    da = lib.db.detail(a);
    CHECK(da && ! da->autoTags.contains("Drums") && da->hiddenTags.contains("Drums"));
    nuvo::analysis::TagDictionary other;
    other.applyOverrides(juce::JSON::parse(R"({ "words": { "closed": "Closed" } })"));
    lib.db.setTagDictionary(other);
    CHECK(lib.db.autoTagsStale());
    lib.db.retagAll();
    CHECK(! lib.db.autoTagsStale());
    da = lib.db.detail(a);
    CHECK(da && ! da->autoTags.contains("Drums"));
    auto db2 = lib.db.detail(b);
    CHECK(db2 && db2->autoTags.contains("Closed") && db2->autoTags.contains("Hats"));
    lib.db.unhideTag(a, "Drums");
    da = lib.db.detail(a);
    CHECK(da && da->autoTags.contains("Drums") && da->hiddenTags.isEmpty());

    // A user tag of the same name as an auto tag: removing it leaves the auto tag.
    lib.db.addTag(b, "Hats");
    db2 = lib.db.detail(b);
    CHECK(db2 && db2->userTags.contains("Hats") && ! db2->autoTags.contains("Hats"));
    lib.db.removeTag(b, "Hats");
    db2 = lib.db.detail(b);
    CHECK(db2 && ! db2->userTags.contains("Hats") && db2->autoTags.contains("Hats"));

    // Rename across the library: auto and user tags, hidden marks and smart collections follow; an existing name merges.
    lib.db.addTag(a, "Hats");
    const auto smart = lib.db.createCollection("Hats", 0, juce::JSON::toString(f.toVar(), true));
    lib.db.renameTag("Hats", "Hi-Hats");
    da = lib.db.detail(a);
    db2 = lib.db.detail(b);
    CHECK(da && da->userTags.contains("Hi-Hats") && ! da->userTags.contains("Hats"));
    CHECK(db2 && db2->autoTags.contains("Hi-Hats") && ! db2->autoTags.contains("Hats"));
    CHECK(lib.db.tagUseCount("Hats") == 0 && lib.db.tagUseCount("Hi-Hats") == 2);
    for (const auto& c : lib.db.collections())
        if (c.id == smart)
            CHECK(Filter::fromVar(juce::JSON::parse(c.smartQuery)).tags == juce::StringArray("Hi-Hats"));
    lib.db.renameTag("Closed", "Hi-Hats"); // merge
    CHECK(lib.db.tagUseCount("Closed") == 0 && lib.db.tagUseCount("Hi-Hats") == 2);
    ft.text = "hi-hats";
    CHECK(lib.db.queryIds(ft).size() == 2);

    // Delete: off every sample and out of smart collections.
    lib.db.deleteTag("Hi-Hats");
    CHECK(lib.db.tagUseCount("Hi-Hats") == 0);
    CHECK(! lib.db.allTags().contains("Hi-Hats"));
    for (const auto& c : lib.db.collections())
        if (c.id == smart)
            CHECK(Filter::fromVar(juce::JSON::parse(c.smartQuery)).tags.isEmpty());

    // The dictionary the library was tagged with is remembered: reopening with it reads nothing again; a library
    // object with another dictionary re-tags.
    lib.db.close();
    lib.db.open(lib.dbFile);
    CHECK(! lib.db.autoTagsStale());
    LibraryDatabase fresh;
    fresh.open(lib.dbFile);
    CHECK(fresh.autoTagsStale());
    fresh.close();
}

TEST("library: a version 5 library gains hidden tags and re-tags from names once")
{
    TempLibrary lib;
    const auto rootId = lib.db.addRoot(lib.root);
    const auto id = lib.db.upsertFile(rootId, *lib.db.locate(lib.root.getChildFile("x/Kick_Loop_No_Kick.wav")), "x", "Kick_Loop_No_Kick.wav", 1, 1, true);
    lib.db.close();
    sqlite3* raw = nullptr;
    CHECK(sqlite3_open(lib.dbFile.getFullPathName().toRawUTF8(), &raw) == SQLITE_OK);
    // As a v5 library left it: no hidden_tags or meta, and a Kick tag from the old dictionary.
    CHECK(sqlite3_exec(raw, ("DROP TABLE hidden_tags; DROP TABLE meta; INSERT OR IGNORE INTO tags(name) VALUES('Kick');"
                            + juce::String("INSERT INTO sample_tags(sample_id, tag_id, auto) SELECT " + juce::String(id) + ", id, 1 FROM tags WHERE name='Kick'; PRAGMA user_version=5;")).toRawUTF8(),
                       nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(raw);
    CHECK(lib.db.open(lib.dbFile));
    CHECK(lib.db.autoTagsStale());
    lib.db.retagAll();
    const auto d = lib.db.detail(id);
    CHECK(d && ! d->autoTags.contains("Kick")); // the old dictionary's tag; "no kick" keeps it off now
    lib.db.hideTag(id, "Loop"); // the new table works
    CHECK(lib.db.detail(id)->hiddenTags.contains("Loop"));
}

TEST("library: genres from the files become tags in the genre group; groups follow the dictionary")
{
    TempLibrary lib;
    const auto rootId = lib.db.addRoot(lib.root);
    const auto locFor = [&](const juce::String& rel) { return *lib.db.locate(lib.root.getChildFile(rel)); };
    const auto a = lib.db.upsertFile(rootId, locFor("p/Kick_01.wav"), "p", "Kick_01.wav", 10, 1, true);
    const auto b = lib.db.upsertFile(rootId, locFor("p/Pad_02.wav"), "p", "Pad_02.wav", 10, 1, true);

    // Not read yet: both wait for the scanner's genre pass (offline paths come back as File() and are skipped).
    CHECK(lib.db.ungenred(0, 10).size() == 2);
    lib.db.setGenres({ { a, "Organic House / Progressive House" }, { b, "" } });
    CHECK(lib.db.ungenred(0, 10).empty()); // "" counts as read
    auto da = lib.db.detail(a);
    CHECK(da && da->genre == "Organic House / Progressive House");
    CHECK(da && da->autoTags.contains("Organic House") && da->autoTags.contains("Progressive House") && da->autoTags.contains("Kick"));
    CHECK(lib.db.tagGroup("Organic House") == "genre" && lib.db.tagGroup("Kick") == "sound" && lib.db.tagGroup("Pad") == "sound");
    CHECK(lib.db.allTags(20, "genre") == juce::StringArray({ "Organic House", "Progressive House" }));
    CHECK(lib.db.allTags(20, "sound").contains("Pad") && ! lib.db.allTags(20, "sound").contains("Organic House"));
    Filter f;
    f.text = "organic";
    CHECK(lib.db.queryIds(f).size() == 1);

    // A genre tag can be hidden, and survives a re-tag from the names; user tags start in "other".
    lib.db.hideTag(a, "Progressive House");
    nuvo::analysis::TagDictionary other;
    other.applyOverrides(juce::JSON::parse(R"({ "words": { "pad": "Pads" }, "groups": { "Organic House": "feel", "Mine": "role" } })"));
    lib.db.setTagDictionary(other);
    lib.db.retagAll();
    da = lib.db.detail(a);
    CHECK(da && da->autoTags.contains("Organic House") && ! da->autoTags.contains("Progressive House"));
    CHECK(lib.db.tagGroup("Organic House") == "feel"); // the dictionary's group wins
    CHECK(lib.db.tagGroup("Progressive House") == "genre");
    lib.db.addTag(b, "Dusty");
    lib.db.addTag(b, "Mine");
    CHECK(lib.db.tagGroup("Dusty") == "other" && lib.db.tagGroup("Mine") == "role");

    // A changed file is read again.
    lib.db.upsertFile(rootId, locFor("p/Kick_01.wav"), "p", "Kick_01.wav", 11, 2, true);
    CHECK(lib.db.ungenred(0, 10).size() == 1);
}

TEST("library: a version 6 library gains genres and tag groups")
{
    TempLibrary lib;
    const auto rootId = lib.db.addRoot(lib.root);
    const auto id = lib.db.upsertFile(rootId, *lib.db.locate(lib.root.getChildFile("x/Clap_Tight.wav")), "x", "Clap_Tight.wav", 1, 1, true);
    lib.db.close();
    sqlite3* raw = nullptr;
    CHECK(sqlite3_open(lib.dbFile.getFullPathName().toRawUTF8(), &raw) == SQLITE_OK);
    CHECK(sqlite3_exec(raw, "ALTER TABLE samples DROP COLUMN genre; ALTER TABLE tags DROP COLUMN grp; PRAGMA user_version=6;", nullptr, nullptr, nullptr)
          == SQLITE_OK);
    sqlite3_close(raw);
    CHECK(lib.db.open(lib.dbFile));
    CHECK(lib.db.tagGroup("Clap") == "sound");
    CHECK(lib.db.ungenred(0, 10).size() == 1);
    CHECK(lib.db.detail(id)->autoTags.contains("Clap"));
}

TEST("app: the tag dictionary file - starter, reload, rename keeps the group, groups, delete")
{
    juce::TemporaryFile dir("nc-app-tags");
    const auto folder = dir.getFile();
    folder.createDirectory();
    {
        AppCore::Options o;
        o.dataFolder = folder;
        o.openAudioDevice = false;
        o.listenForLink = false;
        o.loadSettings = false;
        AppCore core(o);
        core.scanner.stop();
        CHECK(core.tagDictionaryFile().existsAsFile()); // the starter file
        const auto root = folder.getChildFile("Samples");
        root.getChildFile("Drums").createDirectory();
        const auto rootId = core.db.addRoot(root);
        const auto id = core.db.upsertFile(rootId, *core.db.locate(root.getChildFile("Drums/Hat_Closed.wav")), "Drums", "Hat_Closed.wav", 1, 1, true);
        CHECK(core.db.detail(id)->autoTags.contains("Hats"));

        core.renameTag("Hats", "Hi-Hats");
        auto d = core.db.detail(id);
        CHECK(d && d->autoTags.contains("Hi-Hats") && ! d->autoTags.contains("Hats"));
        CHECK(core.db.tagGroup("Hi-Hats") == "sound");
        core.db.retagAll(); // the dictionary now renames it: a re-read keeps the new name
        CHECK(core.db.detail(id)->autoTags.contains("Hi-Hats"));

        core.setTagGroup("Drums", "role");
        CHECK(core.db.tagGroup("Drums") == "role");
        const auto json = juce::JSON::parse(core.tagDictionaryFile());
        CHECK(json["renames"]["Hats"].toString() == "Hi-Hats");
        CHECK(json["groups"]["Drums"].toString() == "role");

        core.deleteTag("Drums");
        core.db.retagAll();
        CHECK(! core.db.detail(id)->autoTags.contains("Drums"));

        // A broken file is reported, and the last words read stay in use.
        core.tagDictionaryFile().replaceWithText("{ not json");
        CHECK(core.reloadTagDictionary().isNotEmpty());
        CHECK(core.db.tagGroup("Drums") == "role" || core.db.tagUseCount("Drums") == 0);
        core.db.retagAll();
        CHECK(core.db.detail(id)->autoTags.contains("Hi-Hats"));
    }
    folder.deleteRecursively();
}
