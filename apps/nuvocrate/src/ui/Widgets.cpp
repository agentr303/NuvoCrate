#include "Widgets.h"

#include <nuvo/analysis/SampleHints.h>
#include <nuvo/analysis/rk/KeyTypes.h>

namespace nuvocrate
{
juce::TextButton* makeKey(juce::Component& parent, juce::OwnedArray<juce::TextButton>& store, const juce::String& text,
                          const juce::String& tooltip, const juce::String& icon)
{
    auto* b = store.add(new juce::TextButton(text));
    if (tooltip.isNotEmpty())
        b->setTooltip(tooltip);
    if (icon.isNotEmpty())
        b->getProperties().set(look::icon, icon);
    b->setMouseCursor(juce::MouseCursor::PointingHandCursor);
    parent.addAndMakeVisible(b);
    return b;
}

MenuKey* makeMenuKey(juce::Component& parent, juce::OwnedArray<juce::TextButton>& store, const juce::String& text,
                     const juce::String& tooltip, const juce::String& icon)
{
    auto* b = new MenuKey(text);
    store.add(b);
    if (tooltip.isNotEmpty())
        b->setTooltip(tooltip);
    if (icon.isNotEmpty())
        b->getProperties().set(look::icon, icon);
    b->setMouseCursor(juce::MouseCursor::PointingHandCursor);
    parent.addAndMakeVisible(b);
    return b;
}

void paintCaption(juce::Graphics& g, juce::Rectangle<int> r, const juce::String& text, juce::Colour c)
{
    g.setFont(theme::caption(7.5f));
    g.setColour(c);
    g.drawText(text, r, juce::Justification::centredLeft, false);
}

// ---- Tray ------------------------------------------------------------------------------------------------------------
Tray::Tray(const juce::StringArray& labels, int selectedIndex) : current(selectedIndex)
{
    for (int i = 0; i < labels.size(); ++i)
    {
        auto* k = keys.add(new juce::TextButton(labels[i]));
        k->getProperties().set(look::inTray, true);
        k->setClickingTogglesState(false);
        k->setToggleState(i == current, juce::dontSendNotification);
        k->setMouseCursor(juce::MouseCursor::PointingHandCursor);
        k->onClick = [this, i] { setSelected(i, true); };
        addAndMakeVisible(k);
    }
}

void Tray::setSelected(int index, bool notify)
{
    current = index;
    for (int i = 0; i < keys.size(); ++i)
        keys[i]->setToggleState(i == index, juce::dontSendNotification);
    if (notify && onChange)
        onChange(index);
}

void Tray::setLitColour(juce::Colour c)
{
    for (auto* k : keys)
        k->getProperties().set(look::litColour, static_cast<juce::int64>(c.getARGB()));
    repaint();
}

void Tray::setTooltips(const juce::StringArray& tips)
{
    for (int i = 0; i < keys.size() && i < tips.size(); ++i)
        keys[i]->setTooltip(tips[i]);
}

int Tray::idealWidth() const
{
    int w = 4;
    const auto f = theme::semiBold(11.0f);
    for (auto* k : keys)
        w += juce::jmax(26, juce::GlyphArrangement::getStringWidthInt(f, k->getButtonText()) + 18) + 3;
    return w - 3;
}

void Tray::paint(juce::Graphics& g)
{
    g.setColour(theme::track);
    g.fillRoundedRectangle(getLocalBounds().toFloat(), theme::trayRadius);
}

void Tray::resized()
{
    auto r = getLocalBounds().reduced(2);
    const auto f = theme::semiBold(11.0f);
    int natural = 0;
    for (auto* k : keys)
        natural += juce::jmax(26, juce::GlyphArrangement::getStringWidthInt(f, k->getButtonText()) + 18);
    const float scale = natural > 0 ? static_cast<float>(r.getWidth() - 3 * (keys.size() - 1)) / static_cast<float>(natural) : 1.0f;
    for (int i = 0; i < keys.size(); ++i)
    {
        const int w = i == keys.size() - 1 ? r.getWidth()
                                            : juce::roundToInt(juce::jmax(26, juce::GlyphArrangement::getStringWidthInt(f, keys[i]->getButtonText()) + 18) * scale);
        keys[i]->setBounds(r.removeFromLeft(w));
        r.removeFromLeft(3);
    }
}

// ---- Well ------------------------------------------------------------------------------------------------------------
Well::Well(bool withStepper) : stepper(withStepper)
{
    if (stepper)
    {
        for (auto* b : { &minus, &plus })
        {
            b->getProperties().set(look::icon, b == &minus ? "minus" : "plus");
            b->setMouseCursor(juce::MouseCursor::PointingHandCursor);
            addAndMakeVisible(b);
        }
        minus.onClick = [this] {
            if (onStep)
                onStep(juce::ModifierKeys::currentModifiers.isShiftDown() ? -10 : -1);
        };
        plus.onClick = [this] {
            if (onStep)
                onStep(juce::ModifierKeys::currentModifiers.isShiftDown() ? 10 : 1);
        };
        minus.setRepeatSpeed(400, 80);
        plus.setRepeatSpeed(400, 80);
    }
}

void Well::setText(const juce::String& t, juce::Colour colour)
{
    if (t == text && colour == textColour)
        return;
    text = t;
    textColour = colour;
    repaint();
}

juce::Rectangle<int> Well::valueArea() const
{
    auto r = getLocalBounds();
    if (stepper)
    {
        r.removeFromLeft(26 + 3);
        r.removeFromRight(26 + 3);
    }
    return r;
}

void Well::resized()
{
    if (editor != nullptr)
        editor->setBounds(valueArea().reduced(1));
    if (stepper)
    {
        auto r = getLocalBounds();
        minus.setBounds(r.removeFromLeft(26));
        plus.setBounds(r.removeFromRight(26));
    }
}

void Well::paint(juce::Graphics& g)
{
    const auto r = valueArea();
    theme::paintWell(g, r.toFloat());
    auto inner = r.reduced(8, 0);
    if (! dotColour.isTransparent())
    {
        const auto d = inner.removeFromLeft(7).withSizeKeepingCentre(7, 7).toFloat();
        if (dotColour == theme::play)
        {
            g.setColour(theme::play.withAlpha(0.35f));
            g.fillEllipse(d.expanded(2.5f));
        }
        g.setColour(dotColour);
        g.fillEllipse(d);
        inner.removeFromLeft(6);
    }
    g.setFont(big ? theme::semiBold(15.0f) : theme::semiBold(12.0f));
    const int smallW = small.isNotEmpty() ? juce::GlyphArrangement::getStringWidthInt(theme::semiBold(9.0f), small) + 6 : 0;
    const int tw = juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), text);
    auto line = left ? inner : inner.withSizeKeepingCentre(juce::jmin(inner.getWidth(), tw + smallW), inner.getHeight());
    g.setColour(textColour);
    g.drawText(text, line.removeFromLeft(juce::jmin(line.getWidth() - smallW, tw + 1)), juce::Justification::centredLeft, true);
    if (smallW > 0)
    {
        g.setFont(theme::semiBold(9.0f));
        g.setColour(theme::t3);
        g.drawText(small, line.withTrimmedLeft(5), juce::Justification::centredLeft, false);
    }
}

void Well::mouseDown(const juce::MouseEvent&)
{
    dragSteps = 0;
    dragged = false;
}

void Well::mouseDrag(const juce::MouseEvent& e)
{
    if (! onDrag)
        return;
    const int steps = -e.getDistanceFromDragStartY() / 6;
    if (steps != dragSteps)
    {
        onDrag(steps - dragSteps);
        dragSteps = steps;
        dragged = true;
    }
}

void Well::mouseUp(const juce::MouseEvent& e)
{
    if (dragged || ! valueArea().contains(e.getPosition()))
        return;
    if (e.mods.isPopupMenu())
    {
        if (onMenu)
            onMenu();
    }
    else if (onClick)
        onClick();
}

void Well::beginEdit(const juce::String& initial, const juce::String& placeholder, std::function<bool(const juce::String&)> commit)
{
    onCommit = std::move(commit);
    editor = std::make_unique<juce::TextEditor>();
    auto& ed = *editor;
    ed.setFont(big ? theme::semiBold(15.0f) : theme::semiBold(12.0f));
    ed.setJustification(juce::Justification::centredLeft);
    ed.setIndents(8, 0);
    ed.setBorder({});
    ed.setColour(juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
    ed.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    ed.setColour(juce::TextEditor::focusedOutlineColourId, theme::accent);
    ed.setColour(juce::TextEditor::textColourId, theme::t1);
    ed.setColour(juce::TextEditor::highlightColourId, theme::accent.withAlpha(0.35f));
    ed.setColour(juce::CaretComponent::caretColourId, theme::accent);
    ed.setTextToShowWhenEmpty(placeholder, theme::t3);
    ed.setInputRestrictions(16);
    ed.setText(initial, false);
    ed.selectAll();
    ed.onReturnKey = [this] {
        if (onCommit && ! onCommit(editor->getText().trim()))
        {
            editor->setColour(juce::TextEditor::focusedOutlineColourId, theme::rec);
            editor->repaint();
            editor->selectAll();
            return;
        }
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<Well>(this)] {
            if (safe != nullptr)
                safe->endEdit();
        });
    };
    ed.onEscapeKey = [this] {
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<Well>(this)] {
            if (safe != nullptr)
                safe->endEdit();
        });
    };
    ed.onFocusLost = ed.onEscapeKey;
    ed.onTextChange = [this] { editor->setColour(juce::TextEditor::focusedOutlineColourId, theme::accent); };
    addAndMakeVisible(ed);
    ed.setBounds(valueArea().reduced(1));
    ed.grabKeyboardFocus();
    repaint();
}

void Well::endEdit()
{
    editor.reset();
    onCommit = nullptr;
    repaint();
}

std::optional<int> parseTypedKey(const juce::String& raw)
{
    auto text = raw.trim();
    const auto lower = text.toLowerCase();
    if (text.isEmpty() || lower == "-" || lower == "none" || lower == "off" || lower == "no key")
        return -1;
    juce::StringArray words;
    words.addTokens(text, " ", {});
    words.removeEmptyStrings();
    if (words.isEmpty() || words.size() > 2)
        return std::nullopt;
    // Upper-case the note letter so a bare "f" or "bb" reads as a key (the file-name parser wants "F", "Bb").
    auto first = words[0];
    first = first.substring(0, 1).toUpperCase() + first.substring(1);
    const auto hint = nuvo::analysis::parseKeyToken(first, words.size() > 1 ? words[1] : juce::String());
    if (! hint || (words.size() > 1 && ! hint->explicitMode))
        return std::nullopt;
    return rk::keyIndex(hint->tonic, hint->minor);
}

// ---- Waveform colour ---------------------------------------------------------------------------------------------------
std::optional<juce::Colour> toneAt(const std::array<std::uint8_t, 256>& overview, const std::array<std::uint8_t, 256>& tone,
                                   int from, int to)
{
    // The louder columns say more about the colour than the quiet ones around them.
    double sum = 0.0, weight = 0.0;
    for (int i = std::max(0, from); i < std::min(256, to); ++i)
        if (tone[static_cast<std::size_t>(i)] > 0)
        {
            const double w = 0.05 + overview[static_cast<std::size_t>(i)] / 255.0;
            sum += w * tone[static_cast<std::size_t>(i)];
            weight += w;
        }
    if (weight <= 0.0)
        return std::nullopt;
    return theme::toneColour(static_cast<int>(std::lround(sum / weight)));
}

std::optional<juce::ColourGradient> toneGradient(const std::array<std::uint8_t, 256>& overview,
                                                 const std::array<std::uint8_t, 256>& tone, float x0, float x1, bool reversed)
{
    juce::ColourGradient grad;
    grad.point1 = { x0, 0.0f };
    grad.point2 = { x1, 0.0f };
    grad.isRadial = false;
    int stops = 0;
    for (int i = 0; i < 256; i += 2)
        if (const auto c = toneAt(overview, tone, i - 3, i + 5))
        {
            const double centre = (i + 1.0) / 256.0;
            grad.addColour(reversed ? 1.0 - centre : centre, c->withAlpha(0.95f));
            ++stops;
        }
    if (stops == 0)
        return std::nullopt;
    if (stops == 1)
        grad.addColour(0.0, grad.getColour(0));
    return grad;
}

// ---- WaveView --------------------------------------------------------------------------------------------------------
void WaveView::setWave(const Wave& w, bool valid)
{
    overview = w.overview;
    tone = w.tone;
    hasOverview = valid;
    repaint();
}

void WaveView::setPlayhead(float p, bool isPlaying)
{
    if (std::abs(p - playhead) < 0.0005f && isPlaying == playing)
        return;
    playhead = p;
    playing = isPlaying;
    repaint();
}

void WaveView::paint(juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    theme::paintWell(g, r);
    if (! hasOverview)
    {
        g.setFont(theme::medium(12.0f));
        g.setColour(theme::t3);
        g.drawText(emptyText, r, juce::Justification::centred, true);
        return;
    }
    juce::Rectangle<float> rulerArea;
    if (ruler)
    {
        rulerArea = r.removeFromTop(18.0f);
        g.setColour(juce::Colour(0xff1b1b1b));
        g.drawHorizontalLine(static_cast<int>(rulerArea.getBottom()), r.getX(), r.getRight());
    }
    const float mid = r.getCentreY(), half = r.getHeight() * 0.46f;

    // Slice steps (lanes): muted steps shaded.
    if (sliceMutes != 0)
        for (int s = 0; s < 16; ++s)
            if ((sliceMutes >> s) & 1)
            {
                g.setColour(juce::Colour(0xb0000000));
                g.fillRect(juce::Rectangle<float>(r.getX() + r.getWidth() * s / 16.0f, r.getY(), r.getWidth() / 16.0f, r.getHeight()));
            }

    // Beat grid.
    if (gridBeats > 0.0)
    {
        const int n = static_cast<int>(std::ceil(gridBeats - 1.0e-6));
        for (int b = 0; b <= n; ++b)
        {
            const float x = r.getX() + static_cast<float>(b / gridBeats) * r.getWidth();
            const bool bar = b % perBar == 0;
            g.setColour(bar ? theme::gridBar.withAlpha(0.55f) : theme::gridBeat);
            g.drawVerticalLine(juce::roundToInt(x), r.getY(), r.getBottom());
            if (ruler && bar && b < n)
            {
                g.setFont(theme::semiBold(9.0f));
                g.setColour(theme::t3);
                g.drawText(juce::String(b / perBar + 1), juce::Rectangle<float>(x + 4, rulerArea.getY() + 3, 30, 12),
                           juce::Justification::centredLeft, false);
            }
        }
    }

    // The overview, mirrored.
    juce::Path p;
    const int n = 256;
    for (int i = 0; i < n; ++i)
    {
        const int idx = reversed ? n - 1 - i : i;
        const float x = r.getX() + r.getWidth() * (static_cast<float>(i) + 0.5f) / n;
        const float v = overview[static_cast<std::size_t>(idx)] / 255.0f * half;
        if (i == 0)
            p.startNewSubPath(x, mid - v);
        else
            p.lineTo(x, mid - v);
    }
    for (int i = n - 1; i >= 0; --i)
    {
        const int idx = reversed ? n - 1 - i : i;
        const float x = r.getX() + r.getWidth() * (static_cast<float>(i) + 0.5f) / n;
        p.lineTo(x, mid + overview[static_cast<std::size_t>(idx)] / 255.0f * half);
    }
    p.closeSubPath();
    if (auto colours = toneGradient(overview, tone, r.getX(), r.getRight(), reversed))
    {
        juce::Graphics::ScopedSaveState save(g);
        g.reduceClipRegion(p);
        g.setGradientFill(*colours);
        g.fillRect(r);
        g.setGradientFill(juce::ColourGradient(juce::Colours::transparentBlack, 0, r.getY(), juce::Colours::black.withAlpha(theme::live().waveShade), 0, mid, true));
        g.fillRect(r);
    }
    if (const float glow = theme::live().waveGlow; glow > 0.0f)
    {
        // The outline lit in its own colours: a soft wide halo, then a bright thin edge.
        if (auto edge = toneGradient(overview, tone, r.getX(), r.getRight(), reversed))
        {
            auto halo = *edge;
            for (int i = 0; i < halo.getNumColours(); ++i)
                halo.setColour(i, halo.getColour(i).withAlpha(glow * 0.45f));
            g.setGradientFill(halo);
            g.strokePath(p, juce::PathStrokeType(4.0f, juce::PathStrokeType::curved));
            for (int i = 0; i < edge->getNumColours(); ++i)
                edge->setColour(i, edge->getColour(i).brighter(0.35f).withAlpha(juce::jmin(1.0f, glow * 2.6f)));
            g.setGradientFill(*edge);
            g.strokePath(p, juce::PathStrokeType(1.2f, juce::PathStrokeType::curved));
        }
        else
        {
            g.setColour(colour.withAlpha(glow));
            g.strokePath(p, juce::PathStrokeType(1.2f, juce::PathStrokeType::curved));
        }
    }
    else
    {
        g.setGradientFill(juce::ColourGradient(colour.withAlpha(0.95f), 0, r.getY(), colour.withAlpha(0.55f), 0, mid, true));
        g.fillPath(p);
    }

    // Hits.
    g.setColour(juce::Colour(0x55ffffff));
    for (double o : onsets)
    {
        const float x = r.getX() + static_cast<float>(reversed ? 1.0 - o : o) * r.getWidth();
        g.drawVerticalLine(juce::roundToInt(x), r.getBottom() - 6.0f, r.getBottom());
    }

    if (playhead >= 0.0f)
    {
        const float x = r.getX() + playhead * r.getWidth();
        const auto c = playing ? theme::play : theme::t3;
        g.setColour(c.withAlpha(0.3f));
        g.fillRect(juce::Rectangle<float>(x - 3.0f, getLocalBounds().toFloat().getY(), 6.0f, static_cast<float>(getHeight())));
        g.setColour(c);
        g.fillRect(juce::Rectangle<float>(x - 1.0f, getLocalBounds().toFloat().getY(), 2.0f, static_cast<float>(getHeight())));
    }
}

void WaveView::mouseDown(const juce::MouseEvent& e)
{
    if (onSliceClicked && hasOverview)
        onSliceClicked(juce::jlimit(0, 15, static_cast<int>(16.0f * e.position.x / static_cast<float>(juce::jmax(1, getWidth())))));
}
} // namespace nuvocrate
