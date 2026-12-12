#pragma once

// NuvoDeck's look (NUVOCRATE_PLAN.md section 5): its theme tokens, taken from NuvoDeck src/ui/Theme.h (neutral greys,
// readouts cut into wells, the four slot colours) and its typeface, Inter (SIL OFL 1.1, assets/fonts/OFL-Inter.txt).

#include <BinaryData.h>

#include <juce_graphics/juce_graphics.h>

namespace nuvocrate::theme
{
// ---- Looks ----------------------------------------------------------------------------------------------------------
// Three looks, picked in SETTINGS: MONO (greys only), STANDARD (NuvoDeck's) and NEON. The tokens below are the live
// look's: applyLook() rewrites them, so code reads them at paint time (a colour copied into a component keeps the old
// look: see themed()).
enum class Look { monochrome = 0, standard = 1, neon = 2 };

struct Palette
{
    // Surfaces, darkest to lightest.
    juce::Colour hole, background, panel, raised, bodyColour, selected, track, moduleTop, moduleBot, key, keyInTray,
        rowAlt, rowHover, divider;
    // Text, brightest to dimmest; the selected row's text in the results; the accent and its lit text.
    juce::Colour t1, t2, t3, selectedText, accent, litText;
    juce::Colour play, cue, rec;
    juce::Colour slotA, slotB, slotC, slotD;
    juce::Colour waveLow, waveMid, waveMono;
    juce::Colour toneStops[6]; // the waveform's tone scale, low to high (at 0, .22, .40, .55, .75, 1)
    juce::Colour gridBar, gridBeat;
    juce::Colour fitBack, fitText, camBack;
    // How waveforms are drawn: the shade toward their centre line (alpha), how much the results' rows that are not
    // playing are muted (saturation, brightness: 1 = not at all), and the glow on their outline (alpha, 0 = none).
    float waveShade, rowWaveSaturation, rowWaveBrightness, waveGlow;
};

inline const Palette& palette(Look look)
{
    // Text greys are lifted for small sizes on near-black: each still reads a step below the one above.
    static const Palette standard {
        juce::Colour(0xff0a0a0a), juce::Colour(0xff121212), juce::Colour(0xff262626), juce::Colour(0xff333333), juce::Colour(0xff3a3a3a), juce::Colour(0xff424242), juce::Colour(0xff0b0b0b),
        juce::Colour(0xff2c2c2c), juce::Colour(0xff272727), juce::Colour(0xff2e2e2e), juce::Colour(0xff2a2a2a), juce::Colour(0xff0e0e0e), juce::Colour(0xff1a1a1a), juce::Colour(0xff1c1c1c),
        juce::Colour(0xffeeeeee), juce::Colour(0xffb4b4b4), juce::Colour(0xff808080), juce::Colour(0xffffd84d), juce::Colour(0xff1da8ff), juce::Colour(0xffcfeeff),
        juce::Colour(0xff3ddc84), juce::Colour(0xffffb300), juce::Colour(0xffff453a),
        juce::Colour(0xff00c2ff), juce::Colour(0xffff3d81), juce::Colour(0xff9b6bff), juce::Colour(0xffff7a3d),
        juce::Colour(0xff2f6dff), juce::Colour(0xffffa726), juce::Colour(0xff8fd6ff),
        { juce::Colour(0xff2f6dff), juce::Colour(0xff7a5cff), juce::Colour(0xffff5c8a), juce::Colour(0xffffa726), juce::Colour(0xffffe08a), juce::Colour(0xfff4f8ff) },
        juce::Colour(0xffff8a00), juce::Colour(0x40fff3a0),
        juce::Colour(0xff0f3550), juce::Colour(0xff9fdcff), juce::Colour(0xff232323),
        0.44f, 0.75f, 0.6f, 0.0f,
    };
    // Greys only: what is lit, playing or picked reads by brightness. The selected row stays yellow, and errors
    // stay red, so neither is ever missed.
    static const Palette monochrome {
        juce::Colour(0xff080808), juce::Colour(0xff101010), juce::Colour(0xff222222), juce::Colour(0xff2e2e2e), juce::Colour(0xff363636), juce::Colour(0xff3e3e3e), juce::Colour(0xff0a0a0a),
        juce::Colour(0xff282828), juce::Colour(0xff232323), juce::Colour(0xff2b2b2b), juce::Colour(0xff272727), juce::Colour(0xff0d0d0d), juce::Colour(0xff181818), juce::Colour(0xff1a1a1a),
        juce::Colour(0xfff2f2f2), juce::Colour(0xffb8b8b8), juce::Colour(0xff838383), juce::Colour(0xffffd84d), juce::Colour(0xffe6e6e6), juce::Colour(0xffffffff),
        juce::Colour(0xffffffff), juce::Colour(0xffc8c8c8), juce::Colour(0xffff5a50),
        juce::Colour(0xffe0e0e0), juce::Colour(0xffbdbdbd), juce::Colour(0xff9a9a9a), juce::Colour(0xff787878),
        juce::Colour(0xff5a5a5a), juce::Colour(0xffa8a8a8), juce::Colour(0xffd0d0d0),
        { juce::Colour(0xff4a4a4a), juce::Colour(0xff626262), juce::Colour(0xff7c7c7c), juce::Colour(0xff9c9c9c), juce::Colour(0xffc4c4c4), juce::Colour(0xfff4f4f4) },
        juce::Colour(0xffd8d8d8), juce::Colour(0x40ffffff),
        juce::Colour(0xff3a3a3a), juce::Colour(0xffffffff), juce::Colour(0xff1f1f1f),
        0.44f, 0.75f, 0.6f, 0.0f,
    };
    // Blue-black grounds with violet surfaces, and saturated, glowing accents.
    static const Palette neon {
        juce::Colour(0xff07060d), juce::Colour(0xff0c0a16), juce::Colour(0xff1b1630), juce::Colour(0xff261f42), juce::Colour(0xff2c244c), juce::Colour(0xff3a2a66), juce::Colour(0xff08070f),
        juce::Colour(0xff201a38), juce::Colour(0xff1b1630), juce::Colour(0xff231c3d), juce::Colour(0xff1f1937), juce::Colour(0xff0e0b1a), juce::Colour(0xff181330), juce::Colour(0xff1a1530),
        juce::Colour(0xfff1eeff), juce::Colour(0xffbfb6e6), juce::Colour(0xff8a80b3), juce::Colour(0xffffef3a), juce::Colour(0xff00f0ff), juce::Colour(0xffd8fdff),
        juce::Colour(0xff39ff88), juce::Colour(0xffffd400), juce::Colour(0xffff2a6d),
        juce::Colour(0xff00f0ff), juce::Colour(0xffff2bd6), juce::Colour(0xffb14dff), juce::Colour(0xffff8c1a),
        juce::Colour(0xff1f4dff), juce::Colour(0xffff1fcf), juce::Colour(0xff4dfbff),
        { juce::Colour(0xff1f4dff), juce::Colour(0xff8b2bff), juce::Colour(0xffff1fcf), juce::Colour(0xffff5e1a), juce::Colour(0xffffe81f), juce::Colour(0xff00f6ff) },
        juce::Colour(0xffff2bd6), juce::Colour(0x4000f0ff),
        juce::Colour(0xff07384a), juce::Colour(0xff7ff8ff), juce::Colour(0xff1d1834),
        0.12f, 1.0f, 0.88f, 0.35f,
    };
    return look == Look::monochrome ? monochrome : look == Look::neon ? neon : standard;
}

inline Look currentLook = Look::standard;
inline const Palette& live() { return palette(currentLook); }

#define NC_THEME_TOKENS(X) X(hole) X(background) X(panel) X(raised) X(bodyColour) X(selected) X(track) X(moduleTop) \
    X(moduleBot) X(key) X(keyInTray) X(rowAlt) X(rowHover) X(divider) X(t1) X(t2) X(t3) X(selectedText) X(accent) \
    X(litText) X(play) X(cue) X(rec) X(slotA) X(slotB) X(slotC) X(slotD) X(waveLow) X(waveMid) X(waveMono) X(gridBar) \
    X(gridBeat) X(fitBack) X(fitText) X(camBack)

#define NC_THEME_DECLARE(name) inline juce::Colour name = palette(Look::standard).name;
NC_THEME_TOKENS(NC_THEME_DECLARE)
#undef NC_THEME_DECLARE

inline void applyLook(Look look)
{
    currentLook = look;
    const auto& p = palette(look);
#define NC_THEME_ASSIGN(name) name = p.name;
    NC_THEME_TOKENS(NC_THEME_ASSIGN)
#undef NC_THEME_ASSIGN
}
inline void applyLook(int look) { applyLook(static_cast<Look>(juce::jlimit(0, 2, look))); }

// A colour copied out of the theme under any look (a key's lit ring is stored on the key), as the live look has it.
// Anything that is not one of the looks' accents comes back as it was.
inline juce::Colour themed(juce::Colour c)
{
    for (auto look : { Look::standard, Look::monochrome, Look::neon })
    {
        const auto& p = palette(look);
        const auto& now = palette(currentLook);
        const std::pair<juce::Colour, juce::Colour> map[] = { { p.accent, now.accent }, { p.play, now.play }, { p.cue, now.cue },
                                                              { p.rec, now.rec },       { p.slotA, now.slotA }, { p.slotB, now.slotB },
                                                              { p.slotC, now.slotC },   { p.slotD, now.slotD }, { p.t1, now.t1 },
                                                              { p.t2, now.t2 },         { p.t3, now.t3 } };
        for (const auto& [from, to] : map)
            if (c == from)
                return to;
    }
    return c;
}

inline juce::Colour layerColour(int layer)
{
    const juce::Colour c[] = { slotA, slotB, slotC, slotD };
    return c[((layer % 4) + 4) % 4];
}

// A waveform column's colour from where its sound sits (the analysis' tone, 1 low .. 255 high), on the look's scale
// (STANDARD: NuvoDeck's, bass blue through violet and pink to the mids' amber, then pale yellow to near-white highs).
// 0 (no reading): none.
inline juce::Colour toneColour(int tone)
{
    static juce::ColourGradient scale;
    static int builtFor = -1;
    if (builtFor != static_cast<int>(currentLook))
    {
        const auto& s = palette(currentLook).toneStops;
        scale = juce::ColourGradient(s[0], 0.0f, 0.0f, s[5], 1.0f, 0.0f, false);
        scale.addColour(0.22, s[1]);
        scale.addColour(0.40, s[2]);
        scale.addColour(0.55, s[3]);
        scale.addColour(0.75, s[4]);
        builtFor = static_cast<int>(currentLook);
    }
    return scale.getColourAtPosition(juce::jlimit(0.0, 1.0, (tone - 1) / 254.0));
}

inline constexpr float keyRadius = 6.0f, trayRadius = 9.0f, wellRadius = 6.0f, moduleRadius = 6.0f;
inline constexpr int keyHeight = 26, trayKeyHeight = 22;

inline juce::Typeface::Ptr face(const char* data, int size)
{
    return juce::Typeface::createSystemTypefaceFor(data, static_cast<std::size_t>(size));
}
inline juce::Typeface::Ptr regularFace()
{
    static const auto t = face(BinaryData::InterRegular_ttf, BinaryData::InterRegular_ttfSize);
    return t;
}
inline juce::Typeface::Ptr mediumFace()
{
    static const auto t = face(BinaryData::InterMedium_ttf, BinaryData::InterMedium_ttfSize);
    return t;
}
inline juce::Typeface::Ptr semiBoldFace()
{
    static const auto t = face(BinaryData::InterSemiBold_ttf, BinaryData::InterSemiBold_ttfSize);
    return t;
}
inline juce::Typeface::Ptr boldFace()
{
    static const auto t = face(BinaryData::InterBold_ttf, BinaryData::InterBold_ttfSize);
    return t;
}
inline juce::Font font(juce::Typeface::Ptr f, float h, float tracking = 0.022f)
{
    return { juce::FontOptions(std::move(f)).withHeight(h).withKerningFactor(tracking) };
}
inline juce::Font body(float h) { return font(regularFace(), h); }
inline juce::Font medium(float h) { return font(mediumFace(), h); }
inline juce::Font semiBold(float h) { return font(semiBoldFace(), h); }
inline juce::Font bold(float h) { return font(boldFace(), h); }
// Small capitals for captions and module titles, opened up.
inline juce::Font caption(float h = 8.5f) { return font(semiBoldFace(), h, 0.08f); }

// ---- Painters --------------------------------------------------------------------------------------------------------
inline void paintModule(juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setGradientFill(juce::ColourGradient(moduleTop, 0, r.getY(), moduleBot, 0, r.getBottom(), false));
    g.fillRoundedRectangle(r, moduleRadius);
    g.setColour(juce::Colour(0x12ffffff));
    g.drawHorizontalLine(static_cast<int>(r.getY()) + 1, r.getX() + moduleRadius, r.getRight() - moduleRadius);
}

inline void paintWell(juce::Graphics& g, juce::Rectangle<float> r, float radius = wellRadius)
{
    g.setColour(hole);
    g.fillRoundedRectangle(r, radius);
    g.setColour(juce::Colour(0xb0000000));
    g.drawHorizontalLine(static_cast<int>(r.getY()), r.getX() + radius, r.getRight() - radius);
}

// A module's title line: "SOURCES   my folders ............ 1,204".
inline void paintModuleTitle(juce::Graphics& g, juce::Rectangle<int> r, const juce::String& title, const juce::String& sub = {},
                             const juce::String& right = {})
{
    g.setFont(caption(9.5f));
    g.setColour(t1);
    const int tw = juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), title);
    g.drawText(title, r.removeFromLeft(tw + 2), juce::Justification::centredLeft, false);
    if (right.isNotEmpty())
    {
        g.setFont(semiBold(9.5f));
        g.setColour(t2);
        g.drawText(right, r, juce::Justification::centredRight, false);
    }
    if (sub.isNotEmpty())
    {
        g.setFont(body(9.5f));
        g.setColour(t3);
        g.drawText(sub, r.withTrimmedLeft(6).withTrimmedRight(60), juce::Justification::centredLeft, true);
    }
}

inline void paintCamelot(juce::Graphics& g, juce::Rectangle<float> r, const juce::String& code, bool fits)
{
    g.setColour(fits ? fitBack : camBack);
    g.fillRoundedRectangle(r, 4.0f);
    g.setColour(fits ? fitText : t2);
    g.setFont(bold(9.5f));
    g.drawText(code, r, juce::Justification::centred, false);
}
} // namespace nuvocrate::theme
