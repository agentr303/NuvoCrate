#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "Theme.h"

namespace nuvocrate
{
// Button properties the look reads.
namespace look
{
inline const juce::Identifier inTray { "inTray" };      // a key inside a tray (flatter, a step smaller)
inline const juce::Identifier litColour { "litColour" }; // its lit ring's colour (juce::int64 ARGB), default accent
inline const juce::Identifier icon { "icon" };          // "play", "stop", "plus", "minus", "folder", "drag", "gear"
inline const juce::Identifier chip { "chip" };          // a round tag chip
inline const juce::Identifier dim { "dim" };            // caption in t3
inline const juce::Identifier opensMenu { "opensMenu" };
}

// Switches the whole app to a look (theme::Look as int) while it runs: the theme tokens, the look-and-feel's colours,
// colours copied into components, then a repaint of every window.
void applyLookEverywhere(int look);

// Draws one of the small line icons (14 px family, as the mock-up's).
void drawIcon(juce::Graphics& g, const juce::String& name, juce::Rectangle<float> r, juce::Colour c);

class NuvoCrateLookAndFeel : public juce::LookAndFeel_V4
{
public:
    NuvoCrateLookAndFeel();
    void refreshColours(); // after theme::applyLook(): the JUCE widget colours, from the live look

    juce::Typeface::Ptr getTypefaceForFont(const juce::Font&) override;

    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool over, bool down) override;
    void drawButtonText(juce::Graphics&, juce::TextButton&, bool over, bool down) override;
    juce::Font getTextButtonFont(juce::TextButton&, int) override { return theme::semiBold(11.0f); }

    void drawComboBox(juce::Graphics&, int w, int h, bool down, int bx, int by, int bw, int bh, juce::ComboBox&) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override { return theme::semiBold(11.0f); }
    void positionComboBoxText(juce::ComboBox&, juce::Label&) override;

    void fillTextEditorBackground(juce::Graphics&, int w, int h, juce::TextEditor&) override;
    void drawTextEditorOutline(juce::Graphics&, int w, int h, juce::TextEditor&) override;

    void drawLinearSlider(juce::Graphics&, int x, int y, int w, int h, float pos, float min, float max, juce::Slider::SliderStyle,
                          juce::Slider&) override;
    int getSliderThumbRadius(juce::Slider&) override { return 6; }

    void drawScrollbar(juce::Graphics&, juce::ScrollBar&, int x, int y, int w, int h, bool vertical, int thumbPos, int thumbSize,
                       bool over, bool down) override;
    int getDefaultScrollbarWidth() override { return 8; }

    void drawPopupMenuBackground(juce::Graphics&, int w, int h) override;
    juce::Font getPopupMenuFont() override { return theme::medium(12.0f); }

    void drawTableHeaderBackground(juce::Graphics&, juce::TableHeaderComponent&) override;
    void drawTableHeaderColumn(juce::Graphics&, juce::TableHeaderComponent&, const juce::String& name, int id, int w, int h, bool over,
                               bool down, int flags) override;

    void drawTooltip(juce::Graphics&, const juce::String& text, int w, int h) override;
};
} // namespace nuvocrate
