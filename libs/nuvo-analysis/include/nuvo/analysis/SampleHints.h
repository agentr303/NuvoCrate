#pragma once

// What a sample's file name and folders say about it (NUVOCRATE_PLAN.md section 3, "Loop tempo" step 3, and
// section 4, "Auto-tags"). Pure and header-only: juce_core + std only.
//
// Tokens are split on anything that isn't a letter, digit, '#' or '.', and on letter/digit boundaries ("124bpm" is
// "124" + "bpm", "4bars" is "4" + "bars"), so "Bass_Rolling_124bpm_Am.wav", "Bass Rolling 124 BPM Am" and
// "bass-rolling-(124)-am" read the same.
//
// A hint is a cross-check and a tie-breaker, never the answer by itself: the analysis decides, and the hint settles what
// the analysis can't (which octave a loop's tempo is in) or flags a disagreement for the user.

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <vector>

#include <juce_core/juce_core.h>

namespace nuvo::analysis
{
struct KeyHint
{
    int tonic = -1;          // pitch class 0..11
    bool minor = false;
    bool explicitMode = false; // "Am", "Amin", "A major", or a Camelot code; false for a bare letter ("_F_")
};

struct SampleHints
{
    double bpm = 0.0;         // 0: none
    bool bpmMarked = false;   // the number had "bpm" beside it (a bare number in 60..200 is weaker)
    int bars = 0;             // "4bar", "8 bars"
    std::optional<KeyHint> key;
    enum class Type { unknown, loop, oneShot } type = Type::unknown;
    juce::StringArray tags;   // from the tag dictionary, file name and folders
};

// ---- Tokens --------------------------------------------------------------------------------------------------------
inline juce::StringArray tokenise(const juce::String& text)
{
    // 1. Split on anything that isn't a letter, digit, '#' or '.'.
    juce::StringArray pieces;
    juce::String current;
    for (auto c : text)
    {
        if (juce::CharacterFunctions::isLetterOrDigit(c) || c == '#' || c == '.')
            current << c;
        else if (current.isNotEmpty())
        {
            pieces.add(current);
            current.clear();
        }
    }
    if (current.isNotEmpty())
        pieces.add(current);

    // 2. Split each piece into letter and digit runs ("124bpm" -> "124", "bpm"), keeping a Camelot code ("8A",
    //    "12b") whole, '#' with the letters before it, and '.' only inside a number ("123.5").
    juce::StringArray out;
    for (auto piece : pieces)
    {
        piece = piece.trimCharactersAtStart(".").trimCharactersAtEnd(".");
        if (piece.isEmpty())
            continue;
        const bool camelot = piece.length() >= 2 && piece.length() <= 3 && piece.dropLastCharacters(1).containsOnly("0123456789")
                             && juce::String("AaBb").containsChar(piece.getLastCharacter());
        if (camelot)
        {
            out.add(piece);
            continue;
        }
        juce::String run;
        int runKind = 0; // 1 letters, 2 digits
        for (int i = 0; i < piece.length(); ++i)
        {
            const auto c = piece[i];
            int kind = juce::CharacterFunctions::isDigit(c) ? 2 : 1;
            if (c == '.')
                kind = runKind == 2 && i + 1 < piece.length() && juce::CharacterFunctions::isDigit(piece[i + 1]) ? 2 : 0;
            if (kind == 0)
            {
                if (run.isNotEmpty())
                    out.add(run);
                run.clear();
                runKind = 0;
                continue;
            }
            if (runKind != 0 && kind != runKind)
            {
                out.add(run);
                run.clear();
            }
            run << c;
            runKind = kind;
        }
        if (run.isNotEmpty())
            out.add(run);
    }
    return out;
}

// ---- Keys ----------------------------------------------------------------------------------------------------------
// "Am", "A#m", "Bbmin", "F#minor", "Cmaj", "Ebmaj", "8A", "12B", a bare "F" (explicitMode false). Returns nothing for
// anything else. `next` is the following token, for "C major" / "A minor" written as two words.
inline std::optional<KeyHint> parseKeyToken(const juce::String& token, const juce::String& next = {})
{
    // Camelot: 1..12 then A (minor) or B (major).
    if (token.length() >= 2 && token.length() <= 3)
    {
        const auto letter = token.getLastCharacter();
        const auto number = token.dropLastCharacters(1);
        if ((letter == 'A' || letter == 'B' || letter == 'a' || letter == 'b') && number.containsOnly("0123456789"))
        {
            const int n = number.getIntValue();
            if (n >= 1 && n <= 12)
            {
                const bool minor = letter == 'A' || letter == 'a';
                // Camelot number n: major tonic = 7 * (n - 8) mod 12 (8B = C), minor = major tonic + 9 (8A = A).
                const int majorTonic = ((7 * (n - 8)) % 12 + 12) % 12;
                return KeyHint { minor ? (majorTonic + 9) % 12 : majorTonic, minor, true };
            }
        }
    }

    const auto lower = token.toLowerCase();
    if (lower.isEmpty())
        return {};
    static constexpr int letterPitch[7] = { 9, 11, 0, 2, 4, 5, 7 }; // a..g
    const auto first = lower[0];
    if (first < 'a' || first > 'g')
        return {};
    int tonic = letterPitch[first - 'a'];
    juce::String rest = lower.substring(1);
    // Accidentals: '#', "sharp", 's' only before a mode word ("fsm" is rare; not supported), 'b' / "flat".
    if (rest.startsWith("#"))
    {
        tonic = (tonic + 1) % 12;
        rest = rest.substring(1);
    }
    else if (rest.startsWith("sharp"))
    {
        tonic = (tonic + 1) % 12;
        rest = rest.substring(5);
    }
    else if (rest.startsWith("flat"))
    {
        tonic = (tonic + 11) % 12;
        rest = rest.substring(4);
    }
    else if (rest.startsWith("b") && ! rest.startsWith("ba")) // "Bb", "Ebm"; not "bass"
    {
        tonic = (tonic + 11) % 12;
        rest = rest.substring(1);
    }

    if (rest.isEmpty())
    {
        const auto nextLower = next.toLowerCase();
        if (nextLower == "minor" || nextLower == "min")
            return KeyHint { tonic, true, true };
        if (nextLower == "major" || nextLower == "maj")
            return KeyHint { tonic, false, true };
        // A bare letter only counts when written upper-case ("_F_"), so words like "a" or "e" are not keys.
        if (token.length() == 1 && juce::CharacterFunctions::isUpperCase(token[0]))
            return KeyHint { tonic, false, false };
        if (token.length() == 2 && (token[1] == '#' || token[1] == 'b') && juce::CharacterFunctions::isUpperCase(token[0]))
            return KeyHint { tonic, false, false };
        return {};
    }
    if (rest == "m" || rest == "min" || rest == "minor" || rest == "mi")
        return KeyHint { tonic, true, true };
    if (rest == "maj" || rest == "major" || rest == "ma")
        return KeyHint { tonic, false, true };
    // An upper-case 'M' alone is major in some packs ("CM"); "Cm" is minor.
    if (token.length() >= 2 && token.getLastCharacter() == 'M' && rest == "m")
        return KeyHint { tonic, false, true };
    return {};
}

// ---- The tag dictionary --------------------------------------------------------------------------------------------
// Words in names -> tags (NUVOCRATE_PLAN.md section 4, "Auto-tags"). Read from the folders between the watched root and
// the file, and from the file name (CamelCase read as words: "WarmChords" is "warm chords"):
//  - a word ("kick", "kck", "bd" -> Kick) or a phrase of up to four words ("full mix", "hi hat", "song starter"), the
//    longest first; a phrase may map to no tag, to keep its words from tagging ("bass house" is a genre, not a bass);
//  - a word joined of known words ("timbaleloop", "openhat", "grandpiano", "bongofill"), split when every piece is a
//    word of three letters or more (or a filler such as "loop", "open", "grand") and at least one gives a tag;
//  - negation: a tag right after "no" / "without" ("drum_loop_no_kick", "nokick") is kept off the sample, wherever else
//    its word appears.
// The app lays the user's own words, renames and removals (tag-dictionary.json in its data folder) over the defaults.
struct TagRule
{
    const char* token; // lower case; a phrase is its words separated by single spaces
    const char* tag;   // "" for no tag
};

inline const std::vector<TagRule>& defaultTagRules()
{
    static const std::vector<TagRule> rules {
        // Drums
        { "kick", "Kick" }, { "kck", "Kick" }, { "bd", "Kick" }, { "bassdrum", "Kick" }, { "kicks", "Kick" }, { "kick drum", "Kick" },
        { "bass drum", "Kick" },
        { "snare", "Snare" }, { "snr", "Snare" }, { "sd", "Snare" }, { "snares", "Snare" }, { "snare drum", "Snare" },
        { "rim", "Rim" }, { "rims", "Rim" }, { "rimshot", "Rim" }, { "rimshots", "Rim" },
        { "clap", "Clap" }, { "clp", "Clap" }, { "claps", "Clap" }, { "snap", "Snap" }, { "snaps", "Snap" },
        { "hat", "Hats" }, { "hats", "Hats" }, { "hh", "Hats" }, { "hihat", "Hats" }, { "hihats", "Hats" }, { "oh", "Hats" }, { "ch", "Hats" },
        { "hi hat", "Hats" }, { "hi hats", "Hats" }, { "hithat", "Hats" }, { "hithats", "Hats" },
        { "cymbal", "Cymbal" }, { "cymbals", "Cymbal" }, { "crash", "Cymbal" }, { "crashes", "Cymbal" }, { "ride", "Ride" }, { "rides", "Ride" },
        { "perc", "Percussion" }, { "percs", "Percussion" }, { "percussion", "Percussion" }, { "percussions", "Percussion" },
        { "conga", "Percussion" }, { "congas", "Percussion" }, { "bongo", "Percussion" }, { "bongos", "Percussion" },
        { "cowbell", "Percussion" }, { "tamb", "Percussion" }, { "tambourine", "Percussion" }, { "timbale", "Percussion" },
        { "timbales", "Percussion" }, { "djembe", "Percussion" }, { "cajon", "Percussion" }, { "cajita", "Percussion" },
        { "clave", "Percussion" }, { "claves", "Percussion" }, { "guiro", "Percussion" }, { "cabasa", "Percussion" },
        { "agogo", "Percussion" }, { "darbuka", "Percussion" }, { "tabla", "Percussion" }, { "udu", "Percussion" },
        { "woodblock", "Percussion" }, { "jamblock", "Percussion" }, { "triangle", "Percussion" }, { "maraca", "Shaker" },
        { "maracas", "Shaker" }, { "shaker", "Shaker" }, { "shakers", "Shaker" }, { "shacker", "Shaker" },
        { "tom", "Tom" }, { "toms", "Tom" }, { "top", "Tops" }, { "tops", "Tops" }, { "toppers", "Tops" }, { "fill", "Fill" }, { "fills", "Fill" },
        { "drum", "Drums" }, { "drums", "Drums" }, { "dl", "Drums" }, { "break", "Break" }, { "breaks", "Break" },
        { "breakbeat", "Break" }, { "breakbeats", "Break" },
        // Bass and synths
        { "bass", "Bass" }, { "bassline", "Bass" }, { "basslines", "Bass" }, { "basses", "Bass" }, { "sub", "Sub" }, { "subs", "Sub" },
        { "808", "808" }, { "808s", "808" }, { "reese", "Reese" },
        { "synth", "Synth" }, { "synths", "Synth" }, { "lead", "Lead" }, { "leads", "Lead" }, { "pad", "Pad" }, { "pads", "Pad" },
        { "pluck", "Pluck" }, { "plucks", "Pluck" }, { "arp", "Arp" }, { "arps", "Arp" }, { "arpeggio", "Arp" }, { "stab", "Stab" },
        { "stabs", "Stab" }, { "seq", "Sequence" }, { "sequence", "Sequence" }, { "sequences", "Sequence" },
        { "melody", "Melody" }, { "melodies", "Melody" }, { "drone", "Drone" }, { "drones", "Drone" },
        // Instruments
        { "chord", "Chords" }, { "chords", "Chords" }, { "keys", "Keys" }, { "key", "Keys" }, { "root key", "" }, { "piano", "Piano" }, { "pianos", "Piano" },
        { "rhodes", "Keys" }, { "epiano", "Keys" }, { "wurli", "Keys" }, { "organ", "Organ" }, { "organs", "Organ" },
        { "guitar", "Guitar" }, { "guitars", "Guitar" }, { "gtr", "Guitar" },
        { "strings", "Strings" }, { "string", "Strings" }, { "violin", "Strings" }, { "viola", "Strings" }, { "cello", "Strings" },
        { "brass", "Brass" }, { "horn", "Brass" }, { "horns", "Brass" }, { "trumpet", "Brass" }, { "trombone", "Brass" },
        { "flute", "Woodwind" }, { "flutes", "Woodwind" }, { "sax", "Woodwind" }, { "saxophone", "Woodwind" }, { "clarinet", "Woodwind" },
        { "bell", "Bells" }, { "bells", "Bells" }, { "mallet", "Mallets" }, { "mallets", "Mallets" }, { "marimba", "Mallets" },
        { "vibraphone", "Mallets" }, { "xylophone", "Mallets" }, { "kalimba", "Kalimba" }, { "mandolin", "Mandolin" },
        { "sitar", "Sitar" }, { "harp", "Harp" },
        // Vocals
        { "vox", "Vocal" }, { "vocal", "Vocal" }, { "vocals", "Vocal" }, { "voice", "Vocal" }, { "voices", "Vocal" },
        { "acapella", "Vocal" }, { "chant", "Vocal" }, { "chants", "Vocal" }, { "spoken", "Vocal" },
        { "chop", "Chop" }, { "chops", "Chop" }, { "adlib", "Vocal" }, { "adlibs", "Vocal" }, { "phrase", "Phrase" }, { "phrases", "Phrase" },
        // FX and textures
        { "fx", "FX" }, { "sfx", "FX" }, { "fxs", "FX" }, { "riser", "Riser" }, { "risers", "Riser" }, { "uplifter", "Riser" },
        { "downlifter", "Downlifter" }, { "downlifters", "Downlifter" }, { "impact", "Impact" }, { "impacts", "Impact" },
        { "sweep", "Sweep" }, { "sweeps", "Sweep" },
        { "noise", "Noise" }, { "atmos", "Atmosphere" }, { "atmo", "Atmosphere" }, { "atmosphere", "Atmosphere" },
        { "atmospheres", "Atmosphere" }, { "ambience", "Atmosphere" }, { "ambient", "Ambient" }, { "texture", "Texture" },
        { "textures", "Texture" }, { "foley", "Foley" }, { "found sound", "Foley" }, { "found sounds", "Foley" },
        { "foundsound", "Foley" }, { "foundsounds", "Foley" }, { "field", "Field Recording" },
        // Whole pieces
        { "full mix", "Full Mix" }, { "fullmix", "Full Mix" }, { "music loop", "Music" }, { "music loops", "Music" }, { "musicloop", "Music" }, { "musicloops", "Music" }, { "music lps", "Music" },
        { "song starter", "Song Starter" }, { "songstarter", "Song Starter" }, { "songstarters", "Song Starter" },
        { "song starters", "Song Starter" }, { "construction kit", "Construction Kit" }, { "construction kits", "Construction Kit" },
        { "stem", "Stem" }, { "stems", "Stem" }, { "demo", "Demo" },
        // Character
        { "acid", "Acid" }, { "303", "Acid" }, { "909", "909" }, { "707", "707" }, { "606", "606" },
        { "shuffle", "Shuffle" }, { "swing", "Shuffle" }, { "groove", "Groove" }, { "glitch", "Glitch" },
        { "lofi", "Lo-fi" }, { "lo fi", "Lo-fi" }, { "vinyl", "Vinyl" }, { "tape", "Tape" }, { "rolling", "Rolling" },
        // Genres whose words would read as sounds
        { "bass house", "" }, { "drum and bass", "" }, { "drum n bass", "" }, { "acid house", "" }, { "acid techno", "" },
        { "breakbeat house", "" },
        // Makers' names whose words would read as sounds
        { "shaman stems", "" },
    };
    return rules;
}

// Pieces a joined word may hold besides tag words: "timbaleloop", "openhat", "grandpiano", "polypluck".
inline const juce::StringArray& defaultTagFillers()
{
    static const juce::StringArray f { "loop", "loops", "hit", "hits", "shot", "shots", "oneshot", "oneshots", "one", "open",
                                       "closed", "off", "grand", "poly", "mono", "layered", "layer", "tonal", "house",
                                       "main", "full", "music", "song", "big", "short", "long", "soft", "hard", "wet", "dry",
                                       "beat", "beats", "sound", "sounds", "electric", "acoustic", "deep", "dark" };
    return f;
}

// Tag groups, for FIND's tray: what makes the sound, its role in a track, its feel, its genre; "other" for the rest
// (the user's own tags start there). Ids are stored; the tray shows them in capitals.
inline const juce::StringArray& tagGroupIds()
{
    static const juce::StringArray g { "sound", "role", "feel", "genre", "other" };
    return g;
}

inline const std::vector<TagRule>& defaultTagGroups() // tag -> group (TagRule's fields: tag, group)
{
    static const std::vector<TagRule> g {
        { "Kick", "sound" }, { "Snare", "sound" }, { "Rim", "sound" }, { "Clap", "sound" }, { "Snap", "sound" }, { "Hats", "sound" },
        { "Cymbal", "sound" }, { "Ride", "sound" }, { "Percussion", "sound" }, { "Shaker", "sound" }, { "Tom", "sound" },
        { "Drums", "sound" }, { "Bass", "sound" }, { "Sub", "sound" }, { "808", "sound" }, { "Reese", "sound" }, { "Synth", "sound" },
        { "Pad", "sound" }, { "Pluck", "sound" }, { "Stab", "sound" }, { "Drone", "sound" }, { "Keys", "sound" }, { "Piano", "sound" },
        { "Organ", "sound" }, { "Guitar", "sound" }, { "Strings", "sound" }, { "Brass", "sound" }, { "Woodwind", "sound" },
        { "Bells", "sound" }, { "Mallets", "sound" }, { "Kalimba", "sound" }, { "Mandolin", "sound" }, { "Sitar", "sound" },
        { "Harp", "sound" }, { "Vocal", "sound" }, { "FX", "sound" }, { "Riser", "sound" }, { "Downlifter", "sound" },
        { "Impact", "sound" }, { "Sweep", "sound" }, { "Noise", "sound" }, { "Atmosphere", "sound" }, { "Texture", "sound" },
        { "Foley", "sound" }, { "Field Recording", "sound" },
        { "Tops", "role" }, { "Fill", "role" }, { "Break", "role" }, { "Lead", "role" }, { "Arp", "role" }, { "Sequence", "role" },
        { "Melody", "role" }, { "Chords", "role" }, { "Chop", "role" }, { "Phrase", "role" }, { "Full Mix", "role" },
        { "Music", "role" }, { "Song Starter", "role" }, { "Construction Kit", "role" }, { "Stem", "role" }, { "Demo", "role" },
        { "Groove", "role" },
        { "Acid", "feel" }, { "909", "feel" }, { "707", "feel" }, { "606", "feel" }, { "Shuffle", "feel" }, { "Glitch", "feel" },
        { "Lo-fi", "feel" }, { "Vinyl", "feel" }, { "Tape", "feel" }, { "Rolling", "feel" }, { "Ambient", "feel" },
    };
    return g;
}

inline const juce::StringArray& defaultTagNegations()
{
    static const juce::StringArray n { "no", "without", "non", "minus", "sans" };
    return n;
}

class TagDictionary
{
public:
    TagDictionary()
    {
        for (const auto& r : defaultTagRules())
            setWord(r.token, r.tag);
        for (const auto& f : defaultTagFillers())
            fillers.insert(f);
        for (const auto& n : defaultTagNegations())
            negations.insert(n);
    }

    static const TagDictionary& defaults()
    {
        static const TagDictionary d;
        return d;
    }

    // The user's layer, as tag-dictionary.json holds it:
    //   { "words": { "djembe": "Percussion", "full mix": "Full Mix", "tape": "" },  word or phrase -> tag ("": none)
    //     "renames": { "Hats": "Hi-Hats", "Tape": "" },                             a tag the words give -> another ("": none)
    //     "negations": [ "ohne" ],                                                   more words that keep the next tag off
    //     "groups": { "Dusty": "feel" } }                                            a tag's group (sound, role, feel, genre, other)
    void applyOverrides(const juce::var& json)
    {
        if (auto* g = json.getProperty("groups", {}).getDynamicObject())
            for (const auto& p : g->getProperties())
                if (tagGroupIds().contains(p.value.toString().trim().toLowerCase()))
                    groups[p.name.toString().trim().toLowerCase()] = p.value.toString().trim().toLowerCase();
        if (auto* w = json.getProperty("words", {}).getDynamicObject())
            for (const auto& p : w->getProperties())
                setWord(p.name.toString(), p.value.toString().trim());
        if (auto* r = json.getProperty("renames", {}).getDynamicObject())
            for (const auto& p : r->getProperties())
                if (p.name.toString().trim().isNotEmpty())
                    renames[p.name.toString().trim().toLowerCase()] = p.value.toString().trim();
        if (const auto* n = json.getProperty("negations", {}).getArray())
            for (const auto& v : *n)
                if (v.toString().trim().isNotEmpty())
                    negations.insert(v.toString().trim().toLowerCase());
    }

    // The tags the folders and the file name give (`fileName` without its folder; its extension is ignored).
    [[nodiscard]] juce::StringArray tagsFor(const juce::String& fileName, const juce::String& folders = {}) const
    {
        const auto name = fileName.containsChar('.') && fileName.upToLastOccurrenceOf(".", false, false).isNotEmpty()
                              ? fileName.upToLastOccurrenceOf(".", false, false)
                              : fileName;
        juce::StringArray found, blocked;
        read(tokenise(folders), found, blocked);
        read(tokenise(name), found, blocked);
        for (const auto& b : blocked)
            found.removeString(b);
        return found;
    }

    // A tag's group: the user's, else the built-in one; "" when neither says (the library keeps what it knows, such as
    // "genre" for a genre read from the file, else "other").
    [[nodiscard]] juce::String groupFor(const juce::String& tag) const
    {
        const auto key = tag.trim().toLowerCase();
        if (const auto it = groups.find(key); it != groups.end())
            return it->second;
        static const std::map<juce::String, juce::String> builtIn = [] {
            std::map<juce::String, juce::String> m;
            for (const auto& r : defaultTagGroups())
                m[juce::String(r.token).toLowerCase()] = r.tag;
            return m;
        }();
        if (const auto it = builtIn.find(key); it != builtIn.end())
            return it->second;
        return {};
    }

    // The tags a file's own genre text gives ("Organic House / Progressive House" -> both), after the renames. Codes
    // and placeholders ("(13)", "Other", "Unknown") give nothing.
    [[nodiscard]] juce::StringArray genreTags(const juce::String& raw) const
    {
        juce::StringArray parts, out;
        parts.addTokens(raw, "/;,|", "\"");
        for (auto p : parts)
        {
            p = p.trim().unquoted().trim();
            while (p.startsWithChar('(') && p.containsChar(')')) // ID3v1 codes: "(13)House" -> "House"
                p = p.fromFirstOccurrenceOf(")", false, false).trim();
            if (p.length() < 2 || p.length() > 40 || p.containsOnly("0123456789 ") || isPlaceholderGenre(p))
                continue;
            if (const auto tag = renamed(p); tag.isNotEmpty())
                out.addIfNotAlreadyThere(tag, true);
        }
        return out;
    }

    // "Other" in a few languages, and a maker's name where a genre should be ("Zenhiser Samples", "www.x.com").
    static bool isPlaceholderGenre(const juce::String& genre)
    {
        static const juce::StringArray placeholders { "other", "others", "unknown", "genre", "none", "misc", "various",
                                                      "sonstiges", "andere", "autre", "autres", "otro", "otros", "altro",
                                                      "outro", "overig", "inne",
                                                      juce::String(juce::CharPointer_UTF8("\xd0\x94\xd1\x80\xd1\x83\xd0\xb3\xd0\xbe\xd0\xb5")) }; // Другое
        if (placeholders.contains(genre.toLowerCase().trim()))
            return true;
        juce::StringArray words;
        words.addTokens(genre.toLowerCase(), " ", {});
        return words.contains("samples") || words.contains("sample") || words.contains("loops") || genre.containsIgnoreCase(".com")
               || genre.containsIgnoreCase("www.");
    }

    // A tag after the user's renames ("" when removed).
    [[nodiscard]] juce::String renamed(juce::String tag) const
    {
        for (int i = 0; i < 8 && tag.isNotEmpty(); ++i) // a few steps of a chain, never a loop
        {
            const auto it = renames.find(tag.toLowerCase());
            if (it == renames.end() || it->second == tag)
                break;
            tag = it->second;
        }
        return tag;
    }

    // Changes whenever the tags it gives could: the library re-tags when this differs from the one it last used.
    [[nodiscard]] juce::String fingerprint() const
    {
        juce::String s("v1|");
        for (const auto& [k, v] : words)
            s << k << '=' << v << ';';
        s << '|';
        for (const auto& f : fillers)
            s << f << ';';
        s << '|';
        for (const auto& n : negations)
            s << n << ';';
        s << '|';
        for (const auto& [k, v] : renames)
            s << k << '>' << v << ';';
        return juce::String::toHexString(s.hashCode64());
    }

private:
    void setWord(const juce::String& token, const juce::String& tag)
    {
        const auto key = tokenise(token).joinIntoString(" ").toLowerCase();
        if (key.isEmpty())
            return;
        words[key] = tag;
        maxPhrase = std::max(maxPhrase, juce::jmin(4, tokenise(key).size()));
    }

    void add(const juce::String& rawTag, bool negated, juce::StringArray& found, juce::StringArray& blocked) const
    {
        const auto tag = renamed(rawTag);
        if (tag.isEmpty())
            return;
        (negated ? blocked : found).addIfNotAlreadyThere(tag);
    }

    void read(const juce::StringArray& tokens, juce::StringArray& found, juce::StringArray& blocked) const
    {
        // CamelCase is words too ("WarmChords", "NoKick", "HiHat"); all capitals or all lower case stay whole.
        juce::StringArray low;
        for (const auto& t : tokens)
        {
            int start = 0;
            for (int k = 1; k < t.length(); ++k)
                if (juce::CharacterFunctions::isUpperCase(t[k]) && juce::CharacterFunctions::isLowerCase(t[k - 1]))
                {
                    low.add(t.substring(start, k).toLowerCase());
                    start = k;
                }
            low.add(t.substring(start).toLowerCase());
        }
        for (int i = 0; i < low.size();)
        {
            if (low[i] == "key" && i + 1 < low.size() && isKeyName(low[i + 1]))
            {
                i += 2; // "Key F", "key_C#m": the musical key, not keys
                continue;
            }
            const bool negated = i > 0 && negations.count(low[i - 1]) != 0;
            int matched = 0;
            for (int len = juce::jmin(maxPhrase, low.size() - i); len >= 1 && matched == 0; --len)
            {
                juce::String key;
                for (int k = 0; k < len; ++k)
                    key << (k > 0 ? " " : "") << low[i + k];
                if (const auto it = words.find(key); it != words.end())
                {
                    add(it->second, negated, found, blocked);
                    matched = len;
                }
            }
            if (matched > 0)
            {
                i += matched;
                continue;
            }
            // A joined word: "timbaleloop", "nokick".
            bool negPrefix = false;
            for (const auto& tag : split(low[i], negPrefix))
                add(tag, negated || negPrefix, found, blocked);
            ++i;
        }
    }

    // "f", "c#", "bb", "am", "f#min", "ebmaj", "8a": a key's name (lower case).
    static bool isKeyName(const juce::String& t)
    {
        if (t.length() >= 2 && t.length() <= 3 && t.dropLastCharacters(1).containsOnly("0123456789") && juce::String("ab").containsChar(t.getLastCharacter()))
            return true;
        if (t.isEmpty() || ! juce::String("abcdefg").containsChar(t[0]))
            return false;
        auto rest = t.substring(1);
        if (rest.startsWithChar('#') || rest.startsWithChar('b'))
            rest = rest.substring(1);
        return rest.isEmpty() || rest == "m" || rest == "min" || rest == "maj" || rest == "minor" || rest == "major";
    }

    // The tags of a word joined of known pieces (fewest pieces), or none. A leading negation ("nokick") is reported.
    [[nodiscard]] juce::StringArray split(const juce::String& word, bool& negPrefix) const
    {
        negPrefix = false;
        const int n = word.length();
        if (n < 6 || n > 40 || ! word.containsOnly("abcdefghijklmnopqrstuvwxyz"))
            return {};
        for (const auto& neg : negations)
            if (word.startsWith(neg) && word.length() - neg.length() >= 3)
                if (auto tags = segment(word.substring(neg.length()), true); ! tags.isEmpty())
                {
                    negPrefix = true;
                    return tags;
                }
        return segment(word, false);
    }

    [[nodiscard]] juce::StringArray segment(const juce::String& word, bool allowSingle) const
    {
        const int n = word.length();
        if (allowSingle)
            if (const auto it = words.find(word); it != words.end() && it->second.isNotEmpty())
                return { it->second };
        // best[i]: the fewest pieces covering word[0..i), and where its last piece starts.
        std::vector<int> best(static_cast<std::size_t>(n + 1), 1 << 20), from(static_cast<std::size_t>(n + 1), -1);
        best[0] = 0;
        for (int end = 3; end <= n; ++end)
            for (int start = 0; start <= end - 3; ++start)
            {
                if (best[static_cast<std::size_t>(start)] >= (1 << 20))
                    continue;
                const auto piece = word.substring(start, end);
                const bool known = fillers.count(piece) != 0 || words.count(piece) != 0;
                if (known && best[static_cast<std::size_t>(start)] + 1 < best[static_cast<std::size_t>(end)])
                {
                    best[static_cast<std::size_t>(end)] = best[static_cast<std::size_t>(start)] + 1;
                    from[static_cast<std::size_t>(end)] = start;
                }
            }
        if (best[static_cast<std::size_t>(n)] >= (1 << 20) || best[static_cast<std::size_t>(n)] < 2)
            return {};
        juce::StringArray tags;
        for (int end = n; end > 0; end = from[static_cast<std::size_t>(end)])
        {
            const auto piece = word.substring(from[static_cast<std::size_t>(end)], end);
            if (const auto it = words.find(piece); it != words.end() && it->second.isNotEmpty())
                tags.insert(0, it->second);
        }
        return tags;
    }

    std::map<juce::String, juce::String> words;    // lower-case word or phrase -> tag
    std::set<juce::String> fillers, negations;
    std::map<juce::String, juce::String> renames;  // lower-case tag -> tag
    std::map<juce::String, juce::String> groups;   // lower-case tag -> group id (the user's); not in the fingerprint
    int maxPhrase = 1;
};

// Tokens that look like tempos but are drum-machine names, not tempos.
inline bool isMachineNumber(int n) { return n == 808 || n == 909 || n == 303 || n == 606 || n == 707 || n == 101; }

// ---- Parsing a whole path --------------------------------------------------------------------------------------------
// `fileName`: the name without its folder (the extension is ignored). `folders`: the folders between the watched root
// and the file ("Drums/Loops"), which add tags but never a tempo or key (a "Drums 124" folder holds other tempos).
inline SampleHints parseHints(const juce::String& fileName, const juce::String& folders = {})
{
    SampleHints hints;
    const auto name = fileName.upToLastOccurrenceOf(".", false, false).isNotEmpty() && fileName.containsChar('.')
                          ? fileName.upToLastOccurrenceOf(".", false, false)
                          : fileName;
    const auto tokens = tokenise(name);
    hints.tags = TagDictionary::defaults().tagsFor(name, folders);

    double bareBpm = 0.0;
    for (int i = 0; i < tokens.size(); ++i)
    {
        const auto& t = tokens[i];
        const auto lower = t.toLowerCase();
        const auto next = i + 1 < tokens.size() ? tokens[i + 1] : juce::String();
        const auto prev = i > 0 ? tokens[i - 1].toLowerCase() : juce::String();
        const auto nextLower = next.toLowerCase();

        if (lower == "loop" || lower == "loops")
            hints.type = SampleHints::Type::loop;
        else if (lower == "oneshot" || lower == "oneshots" || lower == "hit" || lower == "hits"
                 || lower == "shot" || lower == "shots" || (lower == "one" && (nextLower == "shot" || nextLower == "shots")))
            hints.type = SampleHints::Type::oneShot;

        if (t.containsOnly("0123456789."))
        {
            const double value = t.getDoubleValue();
            if (nextLower == "bar" || nextLower == "bars")
            {
                const int bars = t.getIntValue();
                if (bars >= 1 && bars <= 64)
                    hints.bars = bars;
                continue;
            }
            // "124bpm" or "bpm124" (the latter only when no tempo was marked yet: "124bpm 4bars" is not "bpm 4").
            if (nextLower == "bpm" || (prev == "bpm" && ! hints.bpmMarked))
            {
                if (value >= 40.0 && value <= 250.0)
                {
                    hints.bpm = value;
                    hints.bpmMarked = true;
                }
                continue;
            }
            const int n = t.getIntValue();
            if (! t.containsChar('.') && isMachineNumber(n))
                continue;
            // A bare number in 60..200 with two or three digits is taken as the tempo when nothing better appears.
            if (t.length() >= 2 && t.length() <= 6 && value >= 60.0 && value <= 200.0 && bareBpm == 0.0 && ! t.startsWith("0"))
                bareBpm = value;
            continue;
        }

        if (! hints.key.has_value())
            if (auto k = parseKeyToken(t, next))
                hints.key = k;
    }
    if (hints.bpm == 0.0 && bareBpm > 0.0)
        hints.bpm = bareBpm;
    if (hints.bpm > 0.0 || hints.bars > 0)
        if (hints.type == SampleHints::Type::unknown)
            hints.type = SampleHints::Type::loop;
    return hints;
}
} // namespace nuvo::analysis
