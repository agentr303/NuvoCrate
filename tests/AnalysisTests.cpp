// nuvo-analysis: the sample stages (file-name hints, loop tempo, loop or one-shot, key, one-shot root, metadata) and
// the playback render, on synthesised audio with known answers.

#include "TestSupport.h"

#include <functional>

#include <juce_audio_formats/juce_audio_formats.h>

#include <nuvo/analysis/Loudness.h>
#include <nuvo/analysis/OneShotPitch.h>
#include <nuvo/analysis/PlaybackRender.h>
#include <nuvo/analysis/SampleFile.h>
#include <nuvo/analysis/TextMetadata.h>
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

TEST("tags: phrases, joined words, negation, genres, user words and renames")
{
    const auto& d = TagDictionary::defaults();
    const auto has = [](const juce::StringArray& tags, const char* t) { return tags.contains(t); };

    // "no kick" keeps Kick off, wherever else the word is; the rest still tags.
    auto t = d.tagsFor("ZEN_PAR_120_drum_no_kick_spiritual.wav", "loops/drum_loops/drum_loops_no_kick");
    CHECK(has(t, "Drums") && ! has(t, "Kick"));
    t = d.tagsFor("Top_Loop_NoKick_124.wav");
    CHECK(has(t, "Tops") && ! has(t, "Kick"));
    t = d.tagsFor("Drum Loop without Hi Hat 01.wav");
    CHECK(has(t, "Drums") && ! has(t, "Hats"));
    CHECK(has(d.tagsFor("Kick_Tight_04.wav"), "Kick"));

    // Phrases, longest first; a phrase that is a genre gives nothing.
    t = d.tagsFor("024 Full Mix 138bpm G - PROGTRANCE Zenhiser.wav");
    CHECK(has(t, "Full Mix"));
    CHECK(has(d.tagsFor("ZEN_SONI_120_music_loop_michal_G#min.wav"), "Music"));
    CHECK(has(d.tagsFor("Closed Hi Hat 03.wav"), "Hats"));
    t = d.tagsFor("Kick Drum 01.wav");
    CHECK(has(t, "Kick") && ! has(t, "Drums"));
    t = d.tagsFor("Synth 01.wav", "Bass House Essentials/Synths");
    CHECK(has(t, "Synth") && ! has(t, "Bass"));
    CHECK(has(d.tagsFor("01 Song Starter 140bpm Dmin.wav"), "Song Starter"));

    // Joined words: every piece known, at least one a tag word.
    CHECK(has(d.tagsFor("PML_Organica_3_TimbaleLoop_122BPM_008.wav"), "Percussion"));
    CHECK(has(d.tagsFor("PML_Organica_05_OpenHat_Loop_013.wav"), "Hats"));
    CHECK(has(d.tagsFor("GrandPiano_C.wav"), "Piano"));
    t = d.tagsFor("BongoFill_04.wav");
    CHECK(has(t, "Percussion") && has(t, "Fill"));
    t = d.tagsFor("FoleyClapLayerLoop_02.wav");
    CHECK(has(t, "Foley") && has(t, "Clap"));
    CHECK(d.tagsFor("Spiritual_Journey.wav").isEmpty());  // no word reads as a tag
    CHECK(d.tagsFor("Padded_Tomorrow.wav").isEmpty());    // "pad" and "tom" inside other words are not tags
    CHECK(has(d.tagsFor("NoiseKick_01.wav"), "Noise"));    // "no" at the start of "noise" is not a negation
    CHECK(has(d.tagsFor("NoiseKick_01.wav"), "Kick"));
    CHECK(has(d.tagsFor("OE2_100_F#_Pro_WarmChords.wav"), "Chords"));    // CamelCase
    CHECK(! has(d.tagsFor("Perc_Loop_NoKick.wav"), "Kick"));
    CHECK(has(d.tagsFor("HiHat_Open_02.wav"), "Hats"));
    CHECK(! has(d.tagsFor("Bass Pad.wav", "Kit 1 RootKey F 130bpm/Bass"), "Keys")); // the musical key
    CHECK(! has(d.tagsFor("Synth_One_Shot_Key_C.wav"), "Keys"));
    CHECK(has(d.tagsFor("010_122_key_loop_01_organic_f#.wav"), "Keys"));

    // The user's layer: new words, a word taken away, renames (and removal), more negations.
    TagDictionary mine;
    const auto fingerprint = mine.fingerprint();
    mine.applyOverrides(juce::JSON::parse(R"({ "words": { "spiritual": "Mood", "tape": "", "lo-fi drums": "Dusty" },
                                               "renames": { "Hats": "Hi-Hats", "Tops": "" }, "negations": [ "ohne" ] })"));
    CHECK(mine.fingerprint() != fingerprint);
    CHECK(has(mine.tagsFor("Spiritual_Journey.wav"), "Mood"));
    CHECK(! has(mine.tagsFor("Tape_Hiss.wav"), "Tape"));
    CHECK(has(mine.tagsFor("Lo-Fi Drums 90.wav"), "Dusty"));
    t = mine.tagsFor("Hat_Top_Loop.wav");
    CHECK(has(t, "Hi-Hats") && ! has(t, "Hats") && ! has(t, "Tops"));
    CHECK(! has(mine.tagsFor("Loop ohne Kick.wav"), "Kick"));
    CHECK(mine.renamed("hats") == "Hi-Hats");
}

// ---- Genre and other words in the files ---------------------------------------------------------------------------
namespace
{
void putBE32(juce::MemoryBlock& b, juce::uint32 v)
{
    const juce::uint8 x[4] { juce::uint8(v >> 24), juce::uint8(v >> 16), juce::uint8(v >> 8), juce::uint8(v) };
    b.append(x, 4);
}
void putLE32(juce::MemoryBlock& b, juce::uint32 v)
{
    const juce::uint8 x[4] { juce::uint8(v), juce::uint8(v >> 8), juce::uint8(v >> 16), juce::uint8(v >> 24) };
    b.append(x, 4);
}
void putSyncsafe(juce::MemoryBlock& b, juce::uint32 v)
{
    const juce::uint8 x[4] { juce::uint8((v >> 21) & 0x7f), juce::uint8((v >> 14) & 0x7f), juce::uint8((v >> 7) & 0x7f), juce::uint8(v & 0x7f) };
    b.append(x, 4);
}
// An ID3v2 tag: frames of (id, encoding byte + text bytes).
juce::MemoryBlock id3Tag(int major, const std::vector<std::pair<juce::String, juce::MemoryBlock>>& frames)
{
    juce::MemoryBlock body;
    for (const auto& [id, data] : frames)
    {
        body.append(id.toRawUTF8(), 4);
        if (major == 4)
            putSyncsafe(body, static_cast<juce::uint32>(data.getSize()));
        else
            putBE32(body, static_cast<juce::uint32>(data.getSize()));
        const juce::uint8 flags[2] {};
        body.append(flags, 2);
        body.append(data.getData(), data.getSize());
    }
    juce::MemoryBlock tag;
    const juce::uint8 head[6] { 'I', 'D', '3', juce::uint8(major), 0, 0 };
    tag.append(head, 6);
    putSyncsafe(tag, static_cast<juce::uint32>(body.getSize()));
    tag.append(body.getData(), body.getSize());
    return tag;
}
juce::MemoryBlock textFrame(int encoding, const void* bytes, size_t n)
{
    juce::MemoryBlock b;
    const juce::uint8 e = juce::uint8(encoding);
    b.append(&e, 1);
    b.append(bytes, n);
    return b;
}
juce::MemoryBlock latinFrame(const char* text) { return textFrame(0, text, std::strlen(text)); }
} // namespace

TEST("metadata: genre, title and artist from WAV INFO and ID3, MP3, FLAC and Ogg comments, header only")
{
    juce::TemporaryFile dir("nc-meta-test");
    const auto folder = dir.getFile();
    folder.createDirectory();
    const double rate = 44100.0;
    const auto audio = nctest::noiseHit(0.2, rate);

    // WAV with a LIST INFO chunk (JUCE writes it after the audio).
    const auto wavFile = folder.getChildFile("info.wav");
    {
        std::unique_ptr<juce::OutputStream> out(wavFile.createOutputStream());
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor(out, juce::AudioFormatWriterOptions {}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(16)
                                                    .withMetadata(juce::WavAudioFormat::riffInfoGenre, "Organic House / Progressive House")
                                                    .withMetadata(juce::WavAudioFormat::riffInfoTitle, "Stratos")
                                                    .withMetadata(juce::WavAudioFormat::riffInfoArtist, "Zenhiser"));
        writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
    }
    auto m = readTextMetadata(wavFile);
    CHECK_MSG(m.genre == "Organic House / Progressive House", m.genre);
    CHECK(m.title == "Stratos" && m.artist == "Zenhiser");

    // The same with an "id3 " chunk appended: ID3's genre wins, INFO fills what ID3 lacks.
    {
        juce::MemoryBlock bytes;
        wavFile.loadFileAsData(bytes);
        const auto tag = id3Tag(3, { { "TCON", latinFrame("Afro House") } });
        bytes.append("id3 ", 4);
        putLE32(bytes, static_cast<juce::uint32>(tag.getSize()));
        bytes.append(tag.getData(), tag.getSize());
        if (tag.getSize() & 1)
            bytes.append("\0", 1);
        const auto riffSize = static_cast<juce::uint32>(bytes.getSize() - 8);
        std::memcpy(static_cast<char*>(bytes.getData()) + 4, &riffSize, 4); // little-endian host
        wavFile.replaceWithData(bytes.getData(), bytes.getSize());
    }
    m = readTextMetadata(wavFile);
    CHECK_MSG(m.genre == "Afro House", m.genre);
    CHECK(m.title == "Stratos");

    // An MP3's ID3v2.4 tag: UTF-8, two genres; a UTF-16 title; a comment.
    {
        const char genres[] = "House\0Deep House";
        const juce::uint8 title[] { 0xff, 0xfe, 'L', 0, 'o', 0, 'o', 0, 'p', 0 }; // "Loop", UTF-16 LE with BOM
        const char comm[] = "eng\0Made in Lisbon";
        auto tag = id3Tag(4, { { "TCON", textFrame(3, genres, sizeof(genres) - 1) }, { "TIT2", textFrame(1, title, sizeof(title)) },
                                { "COMM", textFrame(0, comm, sizeof(comm) - 1) } });
        tag.append("\xff\xfb\x90\x00 not really audio", 22);
        folder.getChildFile("tagged.mp3").replaceWithData(tag.getData(), tag.getSize());
    }
    m = readTextMetadata(folder.getChildFile("tagged.mp3"));
    CHECK_MSG(m.genre == "House / Deep House", m.genre);
    CHECK_MSG(m.title == "Loop", m.title);
    CHECK_MSG(m.comment == "Made in Lisbon", m.comment);

    // ID3v2.2 (three-letter frames).
    {
        juce::MemoryBlock tag;
        const juce::uint8 head[6] { 'I', 'D', '3', 2, 0, 0 };
        tag.append(head, 6);
        const auto body = latinFrame("Breaks");
        putSyncsafe(tag, static_cast<juce::uint32>(6 + body.getSize()));
        const juce::uint8 fh[6] { 'T', 'C', 'O', 0, 0, juce::uint8(body.getSize()) };
        tag.append(fh, 6);
        tag.append(body.getData(), body.getSize());
        m = {};
        parseId3v2(tag, m);
        CHECK_MSG(m.genre == "Breaks", m.genre);
    }

    // FLAC: a Vorbis comment block (the audio frames aren't needed to read it).
    {
        juce::MemoryBlock vc;
        putLE32(vc, 4);
        vc.append("test", 4);
        putLE32(vc, 2);
        const char* entries[] { "GENRE=Melodic Techno", "TITLE=Glacial" };
        for (const auto* e : entries)
        {
            putLE32(vc, static_cast<juce::uint32>(std::strlen(e)));
            vc.append(e, std::strlen(e));
        }
        juce::MemoryBlock flac;
        flac.append("fLaC", 4);
        const juce::uint8 streaminfo[4] { 0, 0, 0, 34 }; // STREAMINFO, 34 bytes, not the last block
        flac.append(streaminfo, 4);
        juce::MemoryBlock zeros(34, true);
        flac.append(zeros.getData(), 34);
        const juce::uint8 h[4] { 0x80 | 4, 0, juce::uint8(vc.getSize() >> 8), juce::uint8(vc.getSize()) }; // the last: the comment
        flac.append(h, 4);
        flac.append(vc.getData(), vc.getSize());
        folder.getChildFile("x.flac").replaceWithData(flac.getData(), flac.getSize());
    }
    m = readTextMetadata(folder.getChildFile("x.flac"));
    CHECK_MSG(m.genre == "Melodic Techno" && m.title == "Glacial", m.genre + " | " + m.title);

    // Ogg Vorbis, written by JUCE with its comment.
    {
        const auto oggFile = folder.getChildFile("x.ogg");
        std::unique_ptr<juce::OutputStream> out(oggFile.createOutputStream());
        juce::OggVorbisAudioFormat ogg;
        auto writer = ogg.createWriterFor(out, juce::AudioFormatWriterOptions {}.withSampleRate(rate).withNumChannels(1).withQualityOptionIndex(0)
                                                   .withMetadata(juce::OggVorbisAudioFormat::id3genre, "Ambient"));
        CHECK(writer != nullptr);
        if (writer != nullptr)
        {
            writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
            writer.reset();
            m = readTextMetadata(oggFile);
            CHECK_MSG(m.genre == "Ambient", m.genre);
        }
    }

    // Nothing to read: an empty result, never a crash on a truncated or foreign file.
    folder.getChildFile("junk.wav").replaceWithText("RIFF\x10\0\0\0WAVEjunk");
    CHECK(readTextMetadata(folder.getChildFile("junk.wav")).isEmpty());
    CHECK(readTextMetadata(folder.getChildFile("missing.wav")).isEmpty());
    folder.deleteRecursively();
}

TEST("tags: genres split into tags; groups, built in and the user's")
{
    const auto& d = TagDictionary::defaults();
    CHECK(d.genreTags("Organic House / Progressive House") == juce::StringArray({ "Organic House", "Progressive House" }));
    CHECK(d.genreTags("Melodic House & Techno") == juce::StringArray("Melodic House & Techno"));
    CHECK(d.genreTags("(13)House") == juce::StringArray("House"));
    CHECK(d.genreTags("13").isEmpty() && d.genreTags("Other").isEmpty() && d.genreTags("").isEmpty());
    CHECK(d.genreTags("Zenhiser Samples").isEmpty() && d.genreTags("www.loops.com").isEmpty());
    CHECK(d.genreTags(juce::String(juce::CharPointer_UTF8("\xd0\x94\xd1\x80\xd1\x83\xd0\xb3\xd0\xbe\xd0\xb5"))).isEmpty()); // "Other", in Russian
    CHECK(d.genreTags("House; house, Techno") == juce::StringArray({ "House", "Techno" }));
    CHECK(d.groupFor("Kick") == "sound" && d.groupFor("kick") == "sound");
    CHECK(d.groupFor("Full Mix") == "role" && d.groupFor("Acid") == "feel");
    CHECK(d.groupFor("Organic House").isEmpty()); // the library knows it as a genre; the dictionary has no opinion
    TagDictionary mine;
    const auto before = mine.fingerprint();
    mine.applyOverrides(juce::JSON::parse(R"({ "groups": { "Dusty": "feel", "Kick": "other", "X": "nonsense" },
                                               "renames": { "Melodic House & Techno": "Melodic Techno" } })"));
    CHECK(mine.groupFor("dusty") == "feel" && mine.groupFor("Kick") == "other" && mine.groupFor("X").isEmpty());
    CHECK(mine.genreTags("Melodic House & Techno") == juce::StringArray("Melodic Techno"));
    CHECK(mine.fingerprint() != before); // the rename changes tags; groups alone would not
    TagDictionary groupsOnly;
    groupsOnly.applyOverrides(juce::JSON::parse(R"({ "groups": { "Dusty": "feel" } })"));
    CHECK(groupsOnly.fingerprint() == before);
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

TEST("loop tempo: a named tempo that makes whole bars of the length beats the beat finder")
{
    juce::AudioBuffer<float> none(1, 16);
    none.clear();
    // BOS_IEPT_A#m_125_Synth_Lead_Loop_Flash.wav: 15.36 s, 8 bars at 125; the beat finder heard 100 (4:5).
    auto t = loopTempoFromLength(none, 44100.0, 15.36, 100.0, 125.0, 88.0);
    CHECK_MSG(std::abs(t.bpm - 125.0) < 1e-6 && t.wholeBars && std::abs(t.beats - 32.0) < 1e-9 && t.source == "file name",
              juce::String(t.bpm) + " " + t.source);
    // 3:4 (122 heard as 91.5), and a bar count that is not a power of two (3 bars).
    t = loopTempoFromLength(none, 44100.0, 3 * 4 * 60.0 / 122.0, 91.5, 122.0, 88.0);
    CHECK_MSG(std::abs(t.bpm - 122.0) < 1e-6 && std::abs(t.beats - 12.0) < 1e-9 && t.wholeBars, juce::String(t.bpm));
    // A few ms of tail: still the name, at the length's own tempo.
    t = loopTempoFromLength(none, 44100.0, 15.36 + 0.01, 0.0, 125.0, 88.0);
    CHECK(t.source == "file name" && t.wholeBars && std::abs(t.bpm - 125.0) < 0.1);
    // No whole-bar reading at all (a song-length stem): the name's tempo as given, not the beat finder's.
    t = loopTempoFromLength(none, 44100.0, 222.79, 95.3, 122.0, 88.0);
    CHECK_MSG(t.bpm == 122.0 && ! t.wholeBars && t.source == "file name", juce::String(t.bpm));
    // No name: the beat finder, as before.
    t = loopTempoFromLength(none, 44100.0, 222.79, 95.3, 0.0, 88.0);
    CHECK(std::abs(t.bpm - 95.3) < 1e-6 && t.source == "analysis");
}

TEST("loop tempo: an ACID tempo that doesn't make the length gives way to the name")
{
    const double rate = 44100.0;
    const auto loop = nctest::drumLoop(128.0, 4, rate); // 16 beats at 128
    EmbeddedMetadata meta;
    meta.bpm = 120.0; // an ACID chunk left at its default
    meta.beats = 16.0;
    meta.loop = true;
    const auto named = analyseSample(loop, rate, "Arp_128_E.wav", {}, meta);
    CHECK_MSG(std::abs(named.bpm - 128.0) < 0.5 && named.bpmSource == "file name", juce::String(named.bpm) + " " + named.bpmSource);
    // When it does make the length, it is the file's own: kept.
    meta.bpm = 128.0;
    CHECK(analyseSample(loop, rate, "Arp_128_E.wav", {}, meta).bpmSource == "acid");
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
    AnalysisOptions audioOnly; // the name's key not used: only checked against the audio
    audioOnly.useNameKey = false;
    CHECK(! analyseSample(loop, rate, "Chords_120_Am.wav", {}, {}, audioOnly).keyDisagrees);
    CHECK(! analyseSample(loop, rate, "Chords_120_Cmaj.wav", {}, {}, audioOnly).keyDisagrees); // relative major
    CHECK(analyseSample(loop, rate, "Chords_120_F#m.wav", {}, {}, audioOnly).keyDisagrees);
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

// ---- One-shot pitch (OneShotPitch.h) ---------------------------------------------------------------------------------
namespace
{
// A tone whose frequency (Hz, per sample) and partial amplitudes are given; a 2 ms attack, an exponential decay.
juce::AudioBuffer<float> sweptTone(double seconds, double rate, const std::function<double(double)>& hz, std::vector<double> partials,
                                   double decay)
{
    juce::AudioBuffer<float> b(1, static_cast<int>(seconds * rate));
    double phase = 0.0;
    for (int i = 0; i < b.getNumSamples(); ++i)
    {
        const double t = i / rate;
        phase += 2.0 * juce::MathConstants<double>::pi * hz(t) / rate;
        double v = 0.0;
        for (std::size_t h = 0; h < partials.size(); ++h)
            v += partials[h] * std::sin(static_cast<double>(h + 1) * phase);
        b.setSample(0, i, static_cast<float>(0.7 * v * std::min(1.0, t / 0.002) * std::exp(-t * decay)));
    }
    return b;
}
double hzOf(double midi) { return 440.0 * std::pow(2.0, (midi - 69.0) / 12.0); }
} // namespace

TEST("pitch: YIN's difference dips to zero at a sine's period")
{
    const double rate = 48000.0;
    std::vector<float> x(4000);
    for (std::size_t i = 0; i < x.size(); ++i)
        x[i] = static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * 480.0 * static_cast<double>(i) / rate)); // period 100
    const auto d = yinDifference(x.data(), 2000, 300);
    CHECK(d[0] == 1.0);
    CHECK(d[100] < 0.001 && d[200] < 0.001);
    CHECK(d[50] > 1.0); // half a period: the sine against its inverse
}

TEST("pitch: sub-basses and 808s below 40 Hz read in their own octave, to a few cents")
{
    for (double rate : { 44100.0, 48000.0 })
        for (double midi : { 22.3, 24.0, 26.6, 28.0, 31.0 - 0.3, 35.0 }) // A#0 + 30 ct (29.6 Hz) .. B1
        {
            const auto sine = sweptTone(1.5, rate, [&](double) { return hzOf(midi); }, { 1.0 }, 1.5);
            const auto p = trackOneShotPitch(sine, rate);
            CHECK_MSG(std::abs(p.midi - midi) < 0.05 && p.confidence >= 0.6,
                      "sine " + juce::String(midi, 2) + " read " + juce::String(p.midi, 2) + " at " + juce::String(p.confidence, 2));
            // An 808: an octave's drop in its first 50 ms, then the note; distorted.
            auto eight = sweptTone(1.5, rate, [&](double t) { return hzOf(midi) * (1.0 + std::exp(-t / 0.03)); }, { 1.0 }, 1.5);
            for (int i = 0; i < eight.getNumSamples(); ++i)
                eight.setSample(0, i, std::tanh(3.0f * eight.getSample(0, i)));
            const auto q = trackOneShotPitch(eight, rate);
            CHECK_MSG(std::abs(q.midi - midi) < 0.1 && q.confidence >= 0.6,
                      "808 " + juce::String(midi, 2) + " read " + juce::String(q.midi, 2) + " at " + juce::String(q.confidence, 2));
        }
}

TEST("pitch: a short kick reads its tone, past the click and the sweep")
{
    const double rate = 44100.0;
    for (double midi : { 28.0, 31.0, 34.0, 38.0 })
    {
        auto kick = sweptTone(0.35, rate, [&](double t) { return hzOf(midi) + 180.0 * std::exp(-t / 0.012); }, { 1.0 }, 4.0);
        juce::Random random(7);
        for (int i = 0; i < 200; ++i) // a click
            kick.addSample(0, i, 0.3f * (random.nextFloat() * 2.0f - 1.0f));
        const auto p = trackOneShotPitch(kick, rate);
        CHECK_MSG(std::abs(p.midi - midi) < 0.3, "kick " + juce::String(midi, 2) + " read " + juce::String(p.midi, 2));
    }
}

TEST("pitch: a missing fundamental, a bright saw and a high lead read their note, not an octave off")
{
    const double rate = 48000.0;
    for (double midi : { 36.0, 45.0, 57.0, 69.0 })
    {
        const auto missing = sweptTone(1.0, rate, [&](double) { return hzOf(midi); }, { 0.0, 0.5, 0.33, 0.25, 0.2, 0.17 }, 2.0);
        const auto p = trackOneShotPitch(missing, rate);
        CHECK_MSG(std::abs(p.midi - midi) < 0.1, "missing fundamental " + juce::String(midi) + " read " + juce::String(p.midi, 2));
        std::vector<double> saw;
        for (int h = 1; h <= 20; ++h)
            saw.push_back(hzOf(midi) * h < 0.45 * rate ? 1.0 / h : 0.0);
        const auto q = trackOneShotPitch(sweptTone(1.0, rate, [&](double) { return hzOf(midi); }, saw, 2.0), rate);
        CHECK_MSG(std::abs(q.midi - midi) < 0.1, "saw " + juce::String(midi) + " read " + juce::String(q.midi, 2));
    }
    const auto lead = trackOneShotPitch(sweptTone(0.8, rate, [](double) { return hzOf(88.0); }, { 1.0, 0.3 }, 3.0), rate); // E6
    CHECK(std::abs(lead.midi - 88.0) < 0.1);
}

TEST("pitch: a chord is several notes, not one; noise has no pitch")
{
    const double rate = 44100.0;
    for (int root = 0; root < 12; root += 3)
        for (bool minor : { false, true })
        {
            juce::AudioBuffer<float> chord(1, static_cast<int>(0.8 * rate));
            chord.clear();
            for (int iv : { 0, minor ? 3 : 4, 7 })
            {
                const auto note = sweptTone(0.8, rate, [&](double) { return hzOf(48.0 + root + iv); }, { 1.0, 0.5, 0.33, 0.25, 0.2 }, 3.0);
                chord.addFrom(0, 0, note, 0, 0, chord.getNumSamples(), 0.33f);
            }
            const auto p = trackOneShotPitch(chord, rate);
            CHECK_MSG(p.midi < 0.0, "chord on " + juce::String(root) + (minor ? "m" : "") + " read as the note " + juce::String(p.midi, 2));
        }
    for (unsigned seed : { 1u, 2u, 3u, 4u })
        CHECK(trackOneShotPitch(nctest::noiseHit(0.5, rate, seed), rate).midi < 0.0);
}

TEST("pitch: a note tuned a quarter tone off is read, but not as sure")
{
    const double rate = 48000.0;
    const auto between = trackOneShotPitch(sweptTone(1.0, rate, [](double) { return hzOf(45.48); }, { 1.0, 0.5 }, 2.0), rate);
    const auto on = trackOneShotPitch(sweptTone(1.0, rate, [](double) { return hzOf(45.0); }, { 1.0, 0.5 }, 2.0), rate);
    CHECK(std::abs(between.midi - 45.48) < 0.05);
    CHECK(between.confidence < 0.6 && on.confidence >= 0.9);
}

TEST("one-shot root: a lone 1.5 s 808 is a one-shot (one hit is no rhythm); the name's note, and disagreements")
{
    const double rate = 44100.0;
    auto eight = sweptTone(1.5, rate, [](double t) { return hzOf(31.0) * (1.0 + std::exp(-t / 0.03)); }, { 1.0 }, 1.2);
    auto info = analyseSample(eight, rate, "808_04.wav");
    CHECK(info.type == SampleType::oneShot);
    CHECK_MSG(std::abs(info.rootMidi - 31.0) < 0.1 && info.keySource == "pitch", "read " + juce::String(info.rootMidi, 2));
    // The audio is sure, the name says another note: the audio's note, flagged.
    info = analyseSample(eight, rate, "808_04_C.wav");
    CHECK(std::abs(info.rootMidi - 31.0) < 0.1 && info.keyDisagrees);
    info = analyseSample(eight, rate, "808_04_G.wav");
    CHECK(! info.keyDisagrees);
    // A chord stab named for its note: the name's note, in the octave the sound sits in.
    juce::AudioBuffer<float> chord(1, static_cast<int>(0.8 * rate));
    chord.clear();
    for (int iv : { 0, 3, 7 })
        chord.addFrom(0, 0, sweptTone(0.8, rate, [&](double) { return hzOf(50.0 + iv); }, { 1.0, 0.5, 0.33 }, 3.0), 0, 0, chord.getNumSamples(), 0.33f);
    info = analyseSample(chord, rate, "Stab_D.wav");
    CHECK_MSG(info.keySource == "file name" && ((static_cast<int>(std::lround(info.rootMidi)) % 12) == 2), info.keySource + " " + juce::String(info.rootMidi));
}

namespace
{
juce::AudioBuffer<float> twoNotes(double lower, double upper, double rate, std::vector<double> partials = { 1.0, 0.5, 0.33, 0.25, 0.2, 0.17 })
{
    juce::AudioBuffer<float> b(1, static_cast<int>(1.0 * rate));
    b.clear();
    for (double m : { lower, upper })
        b.addFrom(0, 0, sweptTone(1.0, rate, [m](double) { return hzOf(m); }, partials, 2.0), 0, 0, b.getNumSamples(), 0.5f);
    return b;
}
} // namespace

TEST("pitch: two notes at once are both read; a fifth's or a third's root is the lower, a fourth's or a sixth's the upper")
{
    for (double rate : { 44100.0, 48000.0 })
    {
        struct Case
        {
            double lower, upper;
            bool upperRoot;
        };
        for (const auto& c : { Case { 45, 52, false }, Case { 33, 40, false }, Case { 40, 45, true }, Case { 57, 62, true }, Case { 48, 52, false },
                               Case { 50, 53, false }, Case { 43, 52, true }, Case { 52, 60, true }, Case { 36, 52, false } })
        {
            const auto p = trackOneShotPitch(twoNotes(c.lower, c.upper, rate), rate);
            const juce::String what = juce::String(c.lower) + " + " + juce::String(c.upper) + " read " + juce::String(p.lower, 2) + " + " + juce::String(p.upper, 2)
                                      + ", root " + juce::String(p.midi, 2);
            CHECK_MSG(std::abs(p.lower - c.lower) < 0.1 && std::abs(p.upper - c.upper) < 0.2, what);
            CHECK_MSG(std::abs(p.midi - (c.upperRoot ? p.upper : p.lower)) < 0.01 && p.confidence == (c.upperRoot ? 0.5 : 0.75), what);
        }
    }
    // One note is never two: a saw, a square (odd harmonics only), a missing fundamental, a sine.
    const double rate = 48000.0;
    for (double midi : { 33.0, 45.0, 57.0, 69.0 })
        for (const auto& partials : { std::vector<double> { 1.0, 0.5, 0.33, 0.25, 0.2, 0.17, 0.14, 0.12 }, std::vector<double> { 1.0, 0.0, 0.33, 0.0, 0.2, 0.0, 0.14 },
                                      std::vector<double> { 0.0, 0.5, 0.33, 0.25, 0.2, 0.17 }, std::vector<double> { 1.0 } })
        {
            const auto p = trackOneShotPitch(sweptTone(1.0, rate, [&](double) { return hzOf(midi); }, partials, 2.0), rate);
            CHECK_MSG(p.lower < 0.0, "one note " + juce::String(midi) + " read as two");
        }
}

TEST("one-shot root: of two notes, the one the name gives; a key's chord note is no disagreement")
{
    const double rate = 44100.0;
    const auto fourth = twoNotes(45.0, 50.0, rate); // A2 + D3
    auto info = analyseSample(fourth, rate, "Stab_A.wav");
    CHECK_MSG(std::abs(info.rootMidi - 45.0) < 0.1 && info.rootConfidence >= 0.8 && ! info.keyDisagrees, "root " + juce::String(info.rootMidi, 2));
    CHECK(std::abs(info.lowerMidi - 45.0) < 0.1 && std::abs(info.upperMidi - 50.0) < 0.2);
    info = analyseSample(fourth, rate, "Stab_D.wav");
    CHECK(std::abs(info.rootMidi - 50.0) < 0.2 && ! info.keyDisagrees);
    info = analyseSample(fourth, rate, "Stab.wav");
    CHECK(std::abs(info.rootMidi - 50.0) < 0.2 && info.rootConfidence < 0.6); // the upper, by the rule, not sure
    const auto fifth = twoNotes(45.0, 52.0, rate); // A2 + E3
    info = analyseSample(fifth, rate, "Power_C.wav");
    CHECK(std::abs(info.rootMidi - 45.0) < 0.1 && info.keyDisagrees); // the name gives neither note
    info = analyseSample(fifth, rate, "Power_E.wav");
    CHECK(std::abs(info.rootMidi - 52.0) < 0.2 && ! info.keyDisagrees);
    // A single G named for its song's key: G is C minor's fifth, so it fits; a bare "C" names the note, and it is not.
    auto eight = sweptTone(1.5, rate, [](double t) { return hzOf(31.0) * (1.0 + std::exp(-t / 0.03)); }, { 1.0 }, 1.2);
    CHECK(! analyseSample(eight, rate, "808_Cm.wav").keyDisagrees);
    CHECK(! analyseSample(eight, rate, "808_Ebmaj.wav").keyDisagrees);
    CHECK(analyseSample(eight, rate, "808_C.wav").keyDisagrees);
    CHECK(analyseSample(eight, rate, "808_Dm.wav").keyDisagrees);
}

TEST("one-shot root: a minor 7th chord is named from its bass (Cm7 or Cm, never Eb); a root-position triad keeps its root")
{
    const double rate = 44100.0;
    const auto chordOf = [rate](std::vector<int> notes) {
        juce::AudioBuffer<float> b(1, static_cast<int>(0.8 * rate));
        b.clear();
        std::vector<double> saw;
        for (int h = 1; h <= 10; ++h)
            saw.push_back(1.0 / h);
        for (int m : notes)
            b.addFrom(0, 0, sweptTone(0.8, rate, [m](double) { return hzOf(m); }, saw, 3.0), 0, 0, b.getNumSamples(), 0.25f);
        return b;
    };
    for (int root : { 0, 2, 5, 9 })
    {
        const auto info = analyseSample(chordOf({ 48 + root, 51 + root, 55 + root, 58 + root }), rate, "Stab.wav");
        CHECK_MSG(info.keySource == "chord" && (info.keyName == rk::noteName(root) + "m7" || info.keyName == rk::noteName(root) + "m") && std::lround(info.rootMidi) == 48 + root,
                  "m7 on " + juce::String(root) + ": " + info.keySource + " " + info.keyName + " " + juce::String(info.rootMidi, 2));
        const auto major = analyseSample(chordOf({ 48 + root, 52 + root, 55 + root }), rate, "Stab.wav");
        if (major.keySource == "chord")
            CHECK_MSG(major.keyName == rk::noteName(root) && std::lround(major.rootMidi) == 48 + root, "major on " + juce::String(root) + ": " + major.keyName);
    }
}

TEST("one-shot root: a kick named a semitone off its tone is not flagged, two semitones is")
{
    const double rate = 44100.0;
    auto kick = sweptTone(0.6, rate, [](double t) { return hzOf(31.0) + 120.0 * std::exp(-t / 0.01); }, { 1.0 }, 3.0);
    auto info = analyseSample(kick, rate, "Kick_G.wav");
    CHECK_MSG(info.kind == SampleKind::drums && std::abs(info.rootMidi - 31.0) < 0.3 && info.rootConfidence >= 0.6,
              "kind " + juce::String(static_cast<int>(info.kind)) + " root " + juce::String(info.rootMidi, 2) + " at " + juce::String(info.rootConfidence, 2));
    CHECK(! info.keyDisagrees);
    CHECK(! analyseSample(kick, rate, "Kick_F#.wav").keyDisagrees);
    CHECK(! analyseSample(kick, rate, "Kick_G#.wav").keyDisagrees);
    CHECK(analyseSample(kick, rate, "Kick_F.wav").keyDisagrees);
    CHECK(analyseSample(kick, rate, "Bass_F#.wav").keyDisagrees); // a tonal sound's name is its note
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

// ---- Key: major or minor on lone lines, and the file name's key ------------------------------------------------------
namespace
{
// A saw-like arp of the tonic triad (eighths) over a held root in the bass: no other chord to go by.
juce::AudioBuffer<float> triadArp(int tonic, bool minor, double rate)
{
    const double beat = 0.5 * rate; // 120 BPM
    juce::AudioBuffer<float> b(2, static_cast<int>(16 * beat));
    b.clear();
    const int notes[4] = { 0, minor ? 3 : 4, 7, 12 };
    for (int k = 0; k < 32; ++k)
        nctest::addTone(b, rate, 60 + tonic + notes[k % 4], static_cast<int>(k * beat / 2), static_cast<int>(beat / 2), 0.15f, 4.0);
    for (int bar = 0; bar < 4; ++bar)
        nctest::addTone(b, rate, 36 + tonic, static_cast<int>(bar * 4 * beat), static_cast<int>(4 * beat), 0.3f, 0.3);
    return b;
}
} // namespace

TEST("key: a lone minor arp over its root reads minor (the harmonics' major 3rd doesn't decide it); a major one major")
{
    const double rate = 44100.0;
    for (int tonic : { 0, 2, 5, 7, 9, 10 })
        for (bool minor : { true, false })
        {
            const auto info = analyseSample(triadArp(tonic, minor, rate), rate, "arp.wav", {}, {}, {});
            const int want = rk::keyIndex(tonic, minor);
            CHECK_MSG(info.key == want, rk::keyLongName(want) + " read as " + info.keyName);
        }
}

TEST("key: a key the file name states is the key; the detector alone is scored when asked")
{
    const double rate = 44100.0;
    const auto audio = nctest::tonalLoop(9, true, 120.0, 2, rate); // A minor
    // A pack label that disagrees with the audio wins, and there is nothing left to flag.
    auto info = analyseSample(audio, rate, "Synth_Loop_120_Gm.wav", {}, {}, {});
    CHECK(info.key == rk::keyIndex(7, true) && info.keySource == "file name" && ! info.keyDisagrees);
    CHECK(info.camelot == "6A" && info.keyName == "G minor");
    // A bare note letter is not a key (it may be a take or a variation).
    info = analyseSample(audio, rate, "Synth_Loop_120_G.wav", {}, {}, {});
    CHECK(info.keySource != "file name" && info.key == rk::keyIndex(9, true));
    // useNameKey off: the audio's reading, flagged against the name.
    AnalysisOptions blind;
    blind.useNameKey = false;
    info = analyseSample(audio, rate, "Synth_Loop_120_Gm.wav", {}, {}, blind);
    CHECK(info.key == rk::keyIndex(9, true) && info.keyDisagrees);
}
