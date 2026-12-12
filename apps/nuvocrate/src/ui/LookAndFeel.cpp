#include "LookAndFeel.h"

#include <functional>
#include <map>
#include <vector>

namespace nuvocrate
{
namespace
{
// Icons from Lucide (lucide.dev, ISC licence; third_party/lucide/LICENSE.txt): SVG path data on its 24-unit grid, drawn
// as Lucide draws them, stroked with round caps and joins. Rectangles and lines are written as paths.
const std::map<juce::String, std::vector<const char*>>& lucideIcons()
{
    static const std::map<juce::String, std::vector<const char*>> icons {
        { "chevronRight", { "m9 18 6-6-6-6" } },
        { "chevronDown", { "m6 9 6 6 6-6" } },
        { "lock", { "M5 11h14a2 2 0 0 1 2 2v7a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-7a2 2 0 0 1 2-2z", "M7 11V7a5 5 0 0 1 10 0v4" } },
        { "lockOpen", { "M5 11h14a2 2 0 0 1 2 2v7a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-7a2 2 0 0 1 2-2z", "M7 11V7a5 5 0 0 1 9.9-1" } },
        { "link", { "M9 17H7A5 5 0 0 1 7 7h2", "M15 7h2a5 5 0 1 1 0 10h-2", "M8 12h8" } }, // link-horizontal
        { "library", { "M4 3h6a1 1 0 0 1 1 1v16a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1z", "M7 3v18",
                       "M20.4 18.9c.2.5-.1 1.1-.6 1.3l-1.9.7c-.5.2-1.1-.1-1.3-.6L11.1 5.1c-.2-.5.1-1.1.6-1.3l1.9-.7c.5-.2 1.1.1 1.3.6Z" } }, // library-big
        { "folders", { "M20 5a2 2 0 0 1 2 2v7a2 2 0 0 1-2 2H9a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h2.5a1.5 1.5 0 0 1 1.2.6l.6.8a1.5 1.5 0 0 0 1.2.6z",
                       "M3 8.268a2 2 0 0 0-1 1.738V19a2 2 0 0 0 2 2h11a2 2 0 0 0 1.732-1" } },
        { "bookmark", { "M17 3a2 2 0 0 1 2 2v15a1 1 0 0 1-1.496.868l-4.512-2.578a2 2 0 0 0-1.984 0l-4.512 2.578A1 1 0 0 1 5 20V5a2 2 0 0 1 2-2z" } },
        { "wrench", { "M14.7 6.3a1 1 0 0 0 0 1.4l1.6 1.6a1 1 0 0 0 1.4 0l3.106-3.105c.32-.322.863-.22.983.218a6 6 0 0 1-8.259 7.057l-7.91 7.91a1 1 0 0 1-2.999-3l7.91-7.91a6 6 0 0 1 7.057-8.259c.438.12.54.662.219.984z" } },
    };
    return icons;
}
} // namespace

void applyLookEverywhere(int lookIndex)
{
    theme::applyLook(lookIndex);
    if (auto* lf = dynamic_cast<NuvoCrateLookAndFeel*>(&juce::LookAndFeel::getDefaultLookAndFeel()))
        lf->refreshColours();
    std::function<void(juce::Component&)> restyle = [&](juce::Component& c) {
        // Colours a component was given from the theme: carried over to the new look.
        const int ids[] = { juce::TextEditor::textColourId, juce::TextEditor::focusedOutlineColourId, juce::CaretComponent::caretColourId,
                            juce::Slider::trackColourId, juce::Label::textColourId };
        for (const int id : ids)
            if (c.isColourSpecified(id))
                c.setColour(id, theme::themed(c.findColour(id)));
        if (dynamic_cast<juce::TextEditor*>(&c) != nullptr && c.isColourSpecified(juce::TextEditor::highlightColourId))
            c.setColour(juce::TextEditor::highlightColourId, theme::accent.withAlpha(0.35f));
        if (auto* w = dynamic_cast<juce::ResizableWindow*>(&c))
            w->setBackgroundColour(theme::background);
        for (auto* child : c.getChildren())
            restyle(*child);
    };
    auto& desktop = juce::Desktop::getInstance();
    for (int i = 0; i < desktop.getNumComponents(); ++i)
        if (auto* top = desktop.getComponent(i))
        {
            restyle(*top);
            top->sendLookAndFeelChange();
            top->repaint();
        }
}

void drawIcon(juce::Graphics& g, const juce::String& name, juce::Rectangle<float> r, juce::Colour c)
{
    g.setColour(c);
    const auto b = r.withSizeKeepingCentre(std::min(r.getWidth(), r.getHeight()), std::min(r.getWidth(), r.getHeight()));
    if (const auto it = lucideIcons().find(name); it != lucideIcons().end())
    {
        static std::map<juce::String, juce::Path> cache;
        auto& path = cache[name];
        if (path.isEmpty())
            for (const auto* d : it->second)
                path.addPath(juce::Drawable::parseSVGPath(d));
        const float k = b.getWidth() / 24.0f;
        auto p = path;
        p.applyTransform(juce::AffineTransform::scale(k).translated(b.getX(), b.getY()));
        g.strokePath(p, juce::PathStrokeType(std::max(1.2f, 2.2f * k), juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        return;
    }
    const float s = b.getWidth() / 14.0f;
    const auto pt = [&](float x, float y) { return juce::Point<float>(b.getX() + x * s, b.getY() + y * s); };
    juce::Path p;
    const juce::PathStrokeType stroke(1.8f * s, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
    if (name == "play")
    {
        p.addTriangle(pt(4, 2.5f), pt(4, 11.5f), pt(11.5f, 7));
        g.fillPath(p);
        return;
    }
    if (name == "stop")
    {
        g.fillRoundedRectangle(juce::Rectangle<float>(pt(3.5f, 3.5f), pt(10.5f, 10.5f)), 1.5f * s);
        return;
    }
    if (name == "plus" || name == "minus")
    {
        p.startNewSubPath(pt(3, 7));
        p.lineTo(pt(11, 7));
        if (name == "plus")
        {
            p.startNewSubPath(pt(7, 3));
            p.lineTo(pt(7, 11));
        }
    }
    else if (name == "folder")
    {
        p.startNewSubPath(pt(1.5f, 4));
        p.lineTo(pt(5.5f, 4));
        p.lineTo(pt(7, 5.5f));
        p.lineTo(pt(12.5f, 5.5f));
        p.lineTo(pt(12.5f, 11.5f));
        p.lineTo(pt(1.5f, 11.5f));
        p.closeSubPath();
    }
    else if (name == "drag")
    {
        p.startNewSubPath(pt(7, 1.5f));
        p.lineTo(pt(7, 9.5f));
        p.startNewSubPath(pt(4, 6.5f));
        p.lineTo(pt(7, 9.5f));
        p.lineTo(pt(10, 6.5f));
        p.startNewSubPath(pt(2, 10.5f));
        p.lineTo(pt(2, 12.5f));
        p.lineTo(pt(12, 12.5f));
        p.lineTo(pt(12, 10.5f));
    }
    else if (name == "gear")
    {
        p.addEllipse(juce::Rectangle<float>(pt(4.5f, 4.5f), pt(9.5f, 9.5f)));
        for (int i = 0; i < 8; ++i)
        {
            const float a = i * juce::MathConstants<float>::pi / 4.0f;
            p.startNewSubPath(pt(7 + 3.6f * std::cos(a), 7 + 3.6f * std::sin(a)));
            p.lineTo(pt(7 + 5.6f * std::cos(a), 7 + 5.6f * std::sin(a)));
        }
    }
    else if (name == "search")
    {
        p.addEllipse(juce::Rectangle<float>(pt(2, 2), pt(10, 10)));
        p.startNewSubPath(pt(9, 9));
        p.lineTo(pt(12.5f, 12.5f));
    }
    else if (name == "star" || name == "starOn")
    {
        for (int i = 0; i < 10; ++i)
        {
            const float a = -juce::MathConstants<float>::halfPi + i * juce::MathConstants<float>::pi / 5.0f;
            const float rad = i % 2 == 0 ? 6.0f : 2.6f;
            const auto q = pt(7 + rad * std::cos(a), 7.4f + rad * std::sin(a));
            if (i == 0)
                p.startNewSubPath(q);
            else
                p.lineTo(q);
        }
        p.closeSubPath();
        if (name == "starOn")
        {
            g.fillPath(p);
            return;
        }
    }
    else if (name == "heart" || name == "heartOn")
    {
        p.startNewSubPath(pt(7, 12));
        p.cubicTo(pt(1, 8), pt(1.5f, 2.5f), pt(4.5f, 2.5f));
        p.cubicTo(pt(6, 2.5f), pt(7, 4), pt(7, 4.5f));
        p.cubicTo(pt(7, 4), pt(8, 2.5f), pt(9.5f, 2.5f));
        p.cubicTo(pt(12.5f, 2.5f), pt(13, 8), pt(7, 12));
        p.closeSubPath();
        if (name == "heartOn")
        {
            g.fillPath(p);
            return;
        }
    }
    else if (name == "reverse")
    {
        p.startNewSubPath(pt(12, 7));
        p.lineTo(pt(2.5f, 7));
        p.startNewSubPath(pt(5.5f, 4));
        p.lineTo(pt(2.5f, 7));
        p.lineTo(pt(5.5f, 10));
    }
    else if (name == "loop")
    {
        p.addRoundedRectangle(juce::Rectangle<float>(pt(2, 4), pt(12, 11)), 3.0f * s);
        p.startNewSubPath(pt(8, 2));
        p.lineTo(pt(10, 4));
        p.lineTo(pt(8, 6));
    }
    else if (name == "x")
    {
        p.startNewSubPath(pt(3.5f, 3.5f));
        p.lineTo(pt(10.5f, 10.5f));
        p.startNewSubPath(pt(10.5f, 3.5f));
        p.lineTo(pt(3.5f, 10.5f));
    }
    g.strokePath(p, stroke);
}

NuvoCrateLookAndFeel::NuvoCrateLookAndFeel() { refreshColours(); }

void NuvoCrateLookAndFeel::refreshColours()
{
    using namespace theme;
    setColour(juce::ResizableWindow::backgroundColourId, background);
    setColour(juce::TextButton::buttonColourId, key);
    setColour(juce::TextButton::textColourOffId, t1);
    setColour(juce::TextButton::textColourOnId, litText);
    setColour(juce::ComboBox::backgroundColourId, key);
    setColour(juce::ComboBox::textColourId, t1);
    setColour(juce::ComboBox::arrowColourId, t2);
    setColour(juce::ComboBox::outlineColourId, juce::Colours::transparentBlack);
    setColour(juce::TextEditor::backgroundColourId, hole);
    setColour(juce::TextEditor::textColourId, t1);
    setColour(juce::TextEditor::highlightColourId, accent.withAlpha(0.35f));
    setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    setColour(juce::TextEditor::focusedOutlineColourId, accent);
    setColour(juce::CaretComponent::caretColourId, accent);
    setColour(juce::Label::textColourId, t1);
    setColour(juce::ListBox::backgroundColourId, hole);
    setColour(juce::PopupMenu::backgroundColourId, panel);
    setColour(juce::PopupMenu::textColourId, t1);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, selected);
    setColour(juce::PopupMenu::highlightedTextColourId, t1);
    setColour(juce::PopupMenu::headerTextColourId, t3);
    setColour(juce::ScrollBar::thumbColourId, bodyColour);
    setColour(juce::Slider::thumbColourId, t1);
    setColour(juce::Slider::trackColourId, accent);
    setColour(juce::Slider::backgroundColourId, track);
    setColour(juce::Slider::textBoxTextColourId, t1);
    setColour(juce::Slider::textBoxBackgroundColourId, hole);
    setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour(juce::TableHeaderComponent::textColourId, t3);
    setColour(juce::TableHeaderComponent::backgroundColourId, hole);
    setColour(juce::TableHeaderComponent::outlineColourId, divider);
    setColour(juce::TooltipWindow::backgroundColourId, raised);
    setColour(juce::TooltipWindow::textColourId, t1);
    setColour(juce::AlertWindow::backgroundColourId, panel);
    setColour(juce::AlertWindow::textColourId, t1);
    setColour(juce::DirectoryContentsDisplayComponent::highlightColourId, selected);
    setColour(juce::ToggleButton::textColourId, t1);
    setColour(juce::ToggleButton::tickColourId, accent);
    setColour(juce::ToggleButton::tickDisabledColourId, t3);
    setColour(juce::HyperlinkButton::textColourId, accent);
    setDefaultSansSerifTypeface(regularFace());
}

juce::Typeface::Ptr NuvoCrateLookAndFeel::getTypefaceForFont(const juce::Font& f)
{
    if (f.getTypefaceName() == juce::Font::getDefaultSansSerifFontName())
        return f.isBold() ? theme::semiBoldFace() : theme::regularFace();
    return LookAndFeel_V4::getTypefaceForFont(f);
}

void NuvoCrateLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down)
{
    using namespace theme;
    auto r = b.getLocalBounds().toFloat();
    const bool lit = b.getToggleState();
    const bool tray = b.getProperties().getWithDefault(look::inTray, false);
    const bool isChip = b.getProperties().getWithDefault(look::chip, false);
    const auto litCol = b.getProperties().contains(look::litColour)
                            ? themed(juce::Colour(static_cast<juce::uint32>(static_cast<juce::int64>(b.getProperties()[look::litColour]))))
                            : accent;
    const float radius = isChip ? r.getHeight() * 0.5f : keyRadius;
    auto base = isChip ? raised : tray ? (lit ? keyInTray.brighter(0.08f) : keyInTray) : key;
    if (! b.isEnabled())
        base = base.darker(0.3f);
    else if (down)
        base = base.brighter(0.12f);
    else if (over)
        base = base.brighter(0.06f);
    g.setColour(base);
    g.fillRoundedRectangle(r, radius);
    // Lit top edge, dark bottom edge: a key standing on the panel.
    g.setColour(juce::Colour(tray ? 0x0dffffff : 0x12ffffff));
    g.drawHorizontalLine(0, r.getX() + radius, r.getRight() - radius);
    if (! tray && ! isChip)
    {
        g.setColour(juce::Colour(0x80000000));
        g.drawHorizontalLine(static_cast<int>(r.getBottom()) - 1, r.getX() + radius, r.getRight() - radius);
    }
    if (lit)
    {
        g.setColour(litCol);
        g.drawRoundedRectangle(r.reduced(0.5f), radius, 1.0f);
    }
    if (b.getProperties().getWithDefault(look::opensMenu, false))
    {
        juce::Path tri;
        tri.addTriangle(r.getRight() - 7, r.getBottom() - 3, r.getRight() - 3, r.getBottom() - 3, r.getRight() - 3, r.getBottom() - 7);
        g.setColour(t3);
        g.fillPath(tri);
    }
}

void NuvoCrateLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& b, bool, bool)
{
    using namespace theme;
    const bool lit = b.getToggleState();
    const bool isChip = b.getProperties().getWithDefault(look::chip, false);
    const bool dim = b.getProperties().getWithDefault(look::dim, false);
    auto colour = lit ? litText : dim ? t3 : isChip ? t2 : t1;
    if (lit && b.getProperties().contains(look::litColour))
        colour = themed(juce::Colour(static_cast<juce::uint32>(static_cast<juce::int64>(b.getProperties()[look::litColour])))).interpolatedWith(t1, 0.45f);
    if (! b.isEnabled())
        colour = t3;
    auto r = b.getLocalBounds().toFloat();
    const auto iconName = b.getProperties()[look::icon].toString();
    const auto text = b.getButtonText();
    if (iconName.isNotEmpty())
    {
        if (text.isEmpty())
        {
            drawIcon(g, iconName, r.withSizeKeepingCentre(14, 14), colour);
            return;
        }
        g.setFont(isChip ? semiBold(10.0f) : semiBold(11.0f));
        const float tw = juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), text);
        const float total = 14 + 5 + tw;
        auto row = r.withSizeKeepingCentre(total, r.getHeight());
        drawIcon(g, iconName, row.removeFromLeft(14).withSizeKeepingCentre(14, 14), colour);
        row.removeFromLeft(5);
        g.setColour(colour);
        g.drawText(text, row, juce::Justification::centredLeft, false);
        return;
    }
    g.setFont(isChip ? semiBold(10.0f) : semiBold(11.0f));
    g.setColour(colour);
    g.drawText(text, r.reduced(4, 0), juce::Justification::centred, false);
}

void NuvoCrateLookAndFeel::drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box)
{
    using namespace theme;
    const auto r = juce::Rectangle<float>(0, 0, static_cast<float>(w), static_cast<float>(h));
    g.setColour(box.isMouseOver(true) ? key.brighter(0.06f) : key);
    g.fillRoundedRectangle(r, keyRadius);
    g.setColour(juce::Colour(0x12ffffff));
    g.drawHorizontalLine(0, keyRadius, static_cast<float>(w) - keyRadius);
    juce::Path tri;
    const float cx = static_cast<float>(w) - 10.0f, cy = static_cast<float>(h) * 0.5f;
    tri.addTriangle(cx - 3.5f, cy - 1.5f, cx + 3.5f, cy - 1.5f, cx, cy + 2.5f);
    g.setColour(t2);
    g.fillPath(tri);
}

void NuvoCrateLookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label)
{
    label.setBounds(4, 0, box.getWidth() - 20, box.getHeight());
    label.setFont(getComboBoxFont(box));
}

void NuvoCrateLookAndFeel::fillTextEditorBackground(juce::Graphics& g, int w, int h, juce::TextEditor&)
{
    theme::paintWell(g, { 0, 0, static_cast<float>(w), static_cast<float>(h) });
}

void NuvoCrateLookAndFeel::drawTextEditorOutline(juce::Graphics& g, int w, int h, juce::TextEditor& e)
{
    if (e.hasKeyboardFocus(true) && ! e.isReadOnly())
    {
        g.setColour(theme::accent.withAlpha(0.8f));
        g.drawRoundedRectangle(0.5f, 0.5f, static_cast<float>(w) - 1.0f, static_cast<float>(h) - 1.0f, theme::wellRadius, 1.0f);
    }
}

void NuvoCrateLookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float, float,
                                            juce::Slider::SliderStyle style, juce::Slider& s)
{
    using namespace theme;
    if (style != juce::Slider::LinearHorizontal && style != juce::Slider::LinearBar)
    {
        LookAndFeel_V4::drawLinearSlider(g, x, y, w, h, pos, 0, 0, style, s);
        return;
    }
    const auto r = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h));
    const auto trackR = r.withSizeKeepingCentre(r.getWidth(), 4.0f);
    g.setColour(track);
    g.fillRoundedRectangle(trackR, 2.0f);
    const auto fillColour = s.findColour(juce::Slider::trackColourId);
    const bool bipolar = s.getMinimum() < 0.0 && s.getMaximum() > 0.0;
    const float zeroX = bipolar ? static_cast<float>(s.getPositionOfValue(0.0)) : r.getX();
    g.setColour(fillColour);
    g.fillRoundedRectangle(juce::Rectangle<float>(std::min(zeroX, pos), trackR.getY(), std::abs(pos - zeroX), trackR.getHeight()), 2.0f);
    g.setColour(t1);
    g.fillEllipse(juce::Rectangle<float>(10, 10).withCentre({ pos, r.getCentreY() }));
}

void NuvoCrateLookAndFeel::drawScrollbar(juce::Graphics& g, juce::ScrollBar&, int x, int y, int w, int h, bool vertical, int thumbPos,
                                         int thumbSize, bool over, bool down)
{
    auto thumb = vertical ? juce::Rectangle<int>(x + 2, thumbPos, w - 4, thumbSize) : juce::Rectangle<int>(thumbPos, y + 2, thumbSize, h - 4);
    g.setColour(theme::bodyColour.brighter(over || down ? 0.2f : 0.0f));
    g.fillRoundedRectangle(thumb.toFloat(), 2.5f);
}

void NuvoCrateLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int w, int h)
{
    g.fillAll(theme::panel);
    g.setColour(theme::divider);
    g.drawRect(0, 0, w, h);
}

void NuvoCrateLookAndFeel::drawTableHeaderBackground(juce::Graphics& g, juce::TableHeaderComponent& h)
{
    g.fillAll(theme::hole);
    g.setColour(theme::divider);
    g.drawHorizontalLine(h.getHeight() - 1, 0.0f, static_cast<float>(h.getWidth()));
}

void NuvoCrateLookAndFeel::drawTableHeaderColumn(juce::Graphics& g, juce::TableHeaderComponent&, const juce::String& name, int, int w, int h,
                                                 bool over, bool, int flags)
{
    g.setColour(over ? theme::t2 : theme::t3);
    g.setFont(theme::caption(8.5f));
    auto r = juce::Rectangle<int>(0, 0, w, h).reduced(4, 0);
    const bool right = name == "BPM" || name == "ENERGY" || name == "BARS / ROOT";
    if ((flags & (juce::TableHeaderComponent::sortedForwards | juce::TableHeaderComponent::sortedBackwards)) != 0)
    {
        juce::Path tri;
        const float cx = right ? static_cast<float>(r.getX()) + 4.0f : static_cast<float>(r.getRight()) - 4.0f;
        const float cy = static_cast<float>(h) * 0.5f;
        if ((flags & juce::TableHeaderComponent::sortedForwards) != 0)
            tri.addTriangle(cx - 3, cy + 1.5f, cx + 3, cy + 1.5f, cx, cy - 2);
        else
            tri.addTriangle(cx - 3, cy - 1.5f, cx + 3, cy - 1.5f, cx, cy + 2);
        g.fillPath(tri);
        (right ? r.removeFromLeft(10) : r.removeFromRight(10));
    }
    g.drawText(name, r, right ? juce::Justification::centredRight : juce::Justification::centredLeft, true);
}

void NuvoCrateLookAndFeel::drawTooltip(juce::Graphics& g, const juce::String& text, int w, int h)
{
    g.setColour(theme::raised);
    g.fillRoundedRectangle(0, 0, static_cast<float>(w), static_cast<float>(h), 4.0f);
    g.setColour(theme::t1);
    g.setFont(theme::medium(11.5f));
    g.drawFittedText(text, juce::Rectangle<int>(w, h).reduced(6, 3), juce::Justification::centredLeft, 4);
}
} // namespace nuvocrate
