#pragma once

// NuvoDeck's look (NUVOCRATE_PLAN.md section 5): its theme tokens, taken from NuvoDeck src/ui/Theme.h (neutral greys,
// readouts cut into wells, the four slot colours) and its typeface, Inter (SIL OFL 1.1, assets/fonts/OFL-Inter.txt).

#include <BinaryData.h>

#include <juce_graphics/juce_graphics.h>

namespace nuvocrate::theme
{
// Surfaces, darkest to lightest.
inline const juce::Colour hole       { 0xff0a0a0a }; // wells: readouts, fields, the results table
inline const juce::Colour background { 0xff121212 };
inline const juce::Colour panel      { 0xff262626 };
inline const juce::Colour raised     { 0xff333333 };
inline const juce::Colour bodyColour { 0xff3a3a3a };
inline const juce::Colour selected   { 0xff424242 };
inline const juce::Colour track      { 0xff0b0b0b }; // a tray's ground
inline const juce::Colour moduleTop  { 0xff2c2c2c };
inline const juce::Colour moduleBot  { 0xff272727 };
inline const juce::Colour key        { 0xff2e2e2e };
inline const juce::Colour keyInTray  { 0xff2a2a2a };
inline const juce::Colour rowAlt     { 0xff0e0e0e };
inline const juce::Colour rowHover   { 0xff1a1a1a };
inline const juce::Colour divider    { 0xff1c1c1c };

inline const juce::Colour t1 { 0xffe4e4e4 };
inline const juce::Colour t2 { 0xff9e9e9e };
inline const juce::Colour t3 { 0xff686868 };
inline const juce::Colour accent { 0xff1da8ff };
inline const juce::Colour litText { 0xffcfeeff };

inline const juce::Colour play { 0xff3ddc84 };
inline const juce::Colour cue  { 0xffffb300 };
inline const juce::Colour rec  { 0xffff453a };

// Layers A-D wear NuvoDeck's slot colours.
inline const juce::Colour slotA { 0xff00c2ff };
inline const juce::Colour slotB { 0xffff3d81 };
inline const juce::Colour slotC { 0xff9b6bff };
inline const juce::Colour slotD { 0xffff7a3d };
inline juce::Colour layerColour(int layer)
{
    const juce::Colour c[] = { slotA, slotB, slotC, slotD };
    return c[((layer % 4) + 4) % 4];
}

// Waveforms (NuvoDeck's RGB waveform: bass blue, mids amber, highs near-white) and the beat grid.
inline const juce::Colour waveLow  { 0xff2f6dff };
inline const juce::Colour waveMid  { 0xffffa726 };
inline const juce::Colour waveMono { 0xff8fd6ff };
// A waveform column's colour from where its sound sits (the analysis' tone, 1 low .. 255 high), on NuvoDeck's scale:
// bass blue, through violet and pink to the mids' amber, then pale yellow to near-white highs. 0 (no reading): none.
inline juce::Colour toneColour(int tone)
{
    static const juce::ColourGradient scale = [] {
        juce::ColourGradient s(waveLow, 0.0f, 0.0f, juce::Colour(0xfff4f8ff), 1.0f, 0.0f, false);
        s.addColour(0.22, juce::Colour(0xff7a5cff));
        s.addColour(0.40, juce::Colour(0xffff5c8a));
        s.addColour(0.55, waveMid);
        s.addColour(0.75, juce::Colour(0xffffe08a));
        return s;
    }();
    return scale.getColourAtPosition(juce::jlimit(0.0, 1.0, (tone - 1) / 254.0));
}
inline const juce::Colour gridBar  { 0xffff8a00 };
inline const juce::Colour gridBeat { 0x40fff3a0 };

// Fit: a Camelot code that fits the session key.
inline const juce::Colour fitBack { 0xff0f3550 };
inline const juce::Colour fitText { 0xff9fdcff };
inline const juce::Colour camBack { 0xff232323 };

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
inline juce::Font font(juce::Typeface::Ptr f, float h, float tracking = 0.015f)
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
