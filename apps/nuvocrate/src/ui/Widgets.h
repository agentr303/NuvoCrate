#pragma once

// The NuvoDeck building blocks NuvoCrate's screens are made of (NUVOCRATE_PLAN.md section 5): a module (a titled
// panel), a tray of keys for short choices, a well for a value with - / +, and the waveform view.

#include <optional>
#include <utility>

#include <juce_gui_basics/juce_gui_basics.h>

#include "LookAndFeel.h"
#include "core/Wave.h"

namespace nuvocrate
{
juce::TextButton* makeKey(juce::Component& parent, juce::OwnedArray<juce::TextButton>& store, const juce::String& text,
                          const juce::String& tooltip = {}, const juce::String& icon = {});

// A key that also answers a right-click (ctrl-click on a Mac) with onMenu, without clicking or toggling.
class MenuKey : public juce::TextButton
{
public:
    using juce::TextButton::TextButton;
    std::function<void()> onMenu;
    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() && onMenu)
        {
            menuDown = true;
            onMenu();
            return;
        }
        juce::TextButton::mouseDown(e);
    }
    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (! menuDown)
            juce::TextButton::mouseDrag(e);
    }
    void mouseUp(const juce::MouseEvent& e) override
    {
        if (std::exchange(menuDown, false))
            return;
        juce::TextButton::mouseUp(e);
    }

private:
    bool menuDown = false;
};
MenuKey* makeMenuKey(juce::Component& parent, juce::OwnedArray<juce::TextButton>& store, const juce::String& text,
                     const juce::String& tooltip = {}, const juce::String& icon = {});

// A titled panel.
class Module : public juce::Component
{
public:
    explicit Module(juce::String titleText) : title(std::move(titleText)) {}
    void setTitle(const juce::String& t, const juce::String& s = {}, const juce::String& r = {})
    {
        title = t;
        sub = s;
        right = r;
        repaint(0, 0, getWidth(), 22);
    }
    void paint(juce::Graphics& g) override
    {
        theme::paintModule(g, getLocalBounds().toFloat());
        theme::paintModuleTitle(g, getLocalBounds().reduced(8, 0).withTrimmedTop(6).withHeight(13), title, sub, right);
    }
    // The area below the title.
    [[nodiscard]] juce::Rectangle<int> content() const { return getLocalBounds().reduced(8, 0).withTrimmedTop(24).withTrimmedBottom(8); }

private:
    juce::String title, sub, right;
};

// A row of radio keys on a dark tray: "ALL | LOOPS | ONE-SHOTS".
class Tray : public juce::Component
{
public:
    Tray(const juce::StringArray& labels, int selectedIndex = 0);
    void setSelected(int index, bool notify = false);
    [[nodiscard]] int selected() const { return current; }
    void setLitColour(juce::Colour c);
    void setTooltips(const juce::StringArray& tips);
    [[nodiscard]] int idealWidth() const;
    std::function<void(int)> onChange;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    juce::OwnedArray<juce::TextButton> keys;
    int current = 0;
};

// A value cut into the panel, with optional - / + keys beside it and a caption above (caption drawn by the owner).
class Well : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit Well(bool withStepper = false);
    void setText(const juce::String& t, juce::Colour colour = theme::t1);
    void setSmall(const juce::String& s) { small = s; repaint(); }
    void setLeading(juce::Colour dot) { dotColour = dot; repaint(); }
    void setBig(bool b) { big = b; repaint(); }
    void setLeftAligned(bool b) { left = b; repaint(); }
    std::function<void(int)> onStep;      // -1 / +1 (shift: x10 where the owner wants it)
    std::function<void()> onClick;        // clicking the value
    std::function<void()> onMenu;         // right-clicking the value

    // Typing straight into the well: `commit` gets the text on Enter and returns false to reject it (the well flashes
    // and stays open). Escape or clicking away cancels.
    void beginEdit(const juce::String& initial, const juce::String& placeholder, std::function<bool(const juce::String&)> commit);
    [[nodiscard]] bool isEditing() const { return editor != nullptr; }
    std::function<void(int)> onDrag;      // vertical drag, in steps

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;

private:
    [[nodiscard]] juce::Rectangle<int> valueArea() const;
    juce::String text, small;
    juce::Colour textColour = theme::t1, dotColour = juce::Colours::transparentBlack;
    bool big = false, left = false, stepper = false;
    juce::TextButton minus, plus;
    int dragSteps = 0;
    bool dragged = false;
    std::unique_ptr<juce::TextEditor> editor;
    std::function<bool(const juce::String&)> onCommit;
    void endEdit();
};

// A key typed by hand: "Am", "A minor", "F#m", "Bb", "Ebmaj", "8A", "12b" (any case). -1 for "none", "-" or nothing
// typed; std::nullopt when it isn't a key.
std::optional<int> parseTypedKey(const juce::String& text);

// The preview / lane waveform: the 256-point overview coloured by where its sound sits (low blue .. high white), a
// ruler of bars and beats, slices, a playhead.
class WaveView : public juce::Component
{
public:
    void setWave(const Wave& w, bool valid = true);
    void setGrid(double beats, int beatsPerBar) { gridBeats = beats; perBar = beatsPerBar; repaint(); }
    void setOnsets(std::vector<double> fractions) { onsets = std::move(fractions); repaint(); }
    void setPlayhead(float p, bool playing);
    void setColour(juce::Colour c) { colour = c; repaint(); }
    void setReversed(bool r) { reversed = r; repaint(); }
    void setSliceMutes(juce::uint16 m) { sliceMutes = m; repaint(); }
    void setRuler(bool r) { ruler = r; repaint(); }
    void setEmptyText(const juce::String& t) { emptyText = t; repaint(); }
    std::function<void(int step)> onSliceClicked; // 16 steps (lanes)

    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;

private:
    std::array<std::uint8_t, 256> overview {}, tone {};
    bool hasOverview = false, reversed = false, ruler = true, playing = false;
    double gridBeats = 0.0;
    int perBar = 4;
    std::vector<double> onsets;
    float playhead = -1.0f;
    juce::Colour colour = theme::waveMono; // with no tone reading
    juce::uint16 sliceMutes = 0;
    juce::String emptyText;
};

// The colour of the waveform over columns [from, to) of 256 (from the tone, weighted by loudness); none with no reading.
std::optional<juce::Colour> toneAt(const std::array<std::uint8_t, 256>& overview, const std::array<std::uint8_t, 256>& tone,
                                   int from, int to);
// A left-to-right gradient of those colours from x0 to x1; none with no reading.
std::optional<juce::ColourGradient> toneGradient(const std::array<std::uint8_t, 256>& overview,
                                                 const std::array<std::uint8_t, 256>& tone, float x0, float x1, bool reversed);

// Small caption painter: "BPM" above a control.
void paintCaption(juce::Graphics& g, juce::Rectangle<int> r, const juce::String& text, juce::Colour c = theme::t3);
} // namespace nuvocrate
