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
#include <optional>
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
// token (lower case) -> tag. Users can extend it (the app keeps its own copy in its data folder).
struct TagRule
{
    const char* token;
    const char* tag;
};

inline const std::vector<TagRule>& defaultTagRules()
{
    static const std::vector<TagRule> rules {
        { "kick", "Kick" }, { "kck", "Kick" }, { "bd", "Kick" }, { "bassdrum", "Kick" }, { "kicks", "Kick" },
        { "snare", "Snare" }, { "snr", "Snare" }, { "sd", "Snare" }, { "snares", "Snare" }, { "rim", "Rim" }, { "rimshot", "Rim" },
        { "clap", "Clap" }, { "clp", "Clap" }, { "claps", "Clap" }, { "snap", "Snap" }, { "snaps", "Snap" },
        { "hat", "Hats" }, { "hats", "Hats" }, { "hh", "Hats" }, { "hihat", "Hats" }, { "hihats", "Hats" }, { "oh", "Hats" }, { "ch", "Hats" },
        { "cymbal", "Cymbal" }, { "crash", "Cymbal" }, { "ride", "Ride" }, { "rides", "Ride" },
        { "perc", "Percussion" }, { "percs", "Percussion" }, { "percussion", "Percussion" }, { "conga", "Percussion" },
        { "congas", "Percussion" }, { "bongo", "Percussion" }, { "bongos", "Percussion" }, { "shaker", "Shaker" },
        { "shakers", "Shaker" }, { "tom", "Tom" }, { "toms", "Tom" }, { "cowbell", "Percussion" }, { "tamb", "Percussion" },
        { "tambourine", "Percussion" }, { "top", "Tops" }, { "tops", "Tops" }, { "fill", "Fill" }, { "fills", "Fill" },
        { "drum", "Drums" }, { "drums", "Drums" }, { "dl", "Drums" }, { "break", "Break" }, { "breaks", "Break" },
        { "bass", "Bass" }, { "bassline", "Bass" }, { "basses", "Bass" }, { "sub", "Sub" }, { "808", "808" }, { "reese", "Reese" },
        { "synth", "Synth" }, { "synths", "Synth" }, { "lead", "Lead" }, { "leads", "Lead" }, { "pad", "Pad" }, { "pads", "Pad" },
        { "pluck", "Pluck" }, { "plucks", "Pluck" }, { "arp", "Arp" }, { "arps", "Arp" }, { "stab", "Stab" }, { "stabs", "Stab" },
        { "chord", "Chords" }, { "chords", "Chords" }, { "keys", "Keys" }, { "key", "Keys" }, { "piano", "Piano" },
        { "rhodes", "Keys" }, { "epiano", "Keys" }, { "organ", "Organ" }, { "guitar", "Guitar" }, { "gtr", "Guitar" },
        { "strings", "Strings" }, { "string", "Strings" }, { "brass", "Brass" }, { "horn", "Brass" }, { "horns", "Brass" },
        { "flute", "Woodwind" }, { "sax", "Woodwind" }, { "bell", "Bells" }, { "bells", "Bells" },
        { "vox", "Vocal" }, { "vocal", "Vocal" }, { "vocals", "Vocal" }, { "voice", "Vocal" }, { "acapella", "Vocal" },
        { "chop", "Chop" }, { "chops", "Chop" }, { "adlib", "Vocal" }, { "phrase", "Phrase" },
        { "fx", "FX" }, { "sfx", "FX" }, { "riser", "Riser" }, { "risers", "Riser" }, { "uplifter", "Riser" },
        { "downlifter", "Downlifter" }, { "impact", "Impact" }, { "impacts", "Impact" }, { "sweep", "Sweep" },
        { "noise", "Noise" }, { "atmos", "Atmosphere" }, { "atmosphere", "Atmosphere" }, { "ambience", "Atmosphere" },
        { "ambient", "Ambient" }, { "texture", "Texture" }, { "textures", "Texture" }, { "foley", "Foley" },
        { "acid", "Acid" }, { "303", "Acid" }, { "909", "909" }, { "707", "707" }, { "606", "606" },
        { "shuffle", "Shuffle" }, { "swing", "Shuffle" }, { "groove", "Groove" }, { "glitch", "Glitch" },
        { "lofi", "Lo-fi" }, { "vinyl", "Vinyl" }, { "tape", "Tape" }, { "rolling", "Rolling" },
    };
    return rules;
}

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
    const auto& rules = defaultTagRules();

    auto addTagsFrom = [&](const juce::StringArray& ts) {
        for (const auto& t : ts)
        {
            const auto lower = t.toLowerCase();
            for (const auto& r : rules)
                if (lower == r.token)
                    hints.tags.addIfNotAlreadyThere(r.tag);
        }
    };
    addTagsFrom(tokenise(folders));
    addTagsFrom(tokens);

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
