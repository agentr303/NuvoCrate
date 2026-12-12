#include "EditView.h"

#include <nuvo/analysis/rk/KeyTypes.h>

namespace nuvocrate
{
// ---- Lane ------------------------------------------------------------------------------------------------------------
LaneStrip::LaneStrip(AppCore& c, int l) : core(c), lane(l)
{
    const auto colour = theme::layerColour(lane);
    addAndMakeVisible(wave);
    wave.setColour(colour);
    wave.setRuler(false);
    wave.setEmptyText("Empty. In BROWSE, send a sample here with TO LAYER " + juce::String::charToString(static_cast<juce::juce_wchar>('A' + lane)));
    wave.onSliceClicked = [this](int step) {
        sliceMutes ^= static_cast<juce::uint16>(1u << step);
        push();
    };
    mute = makeKey(*this, keys, "M", "Mute this lane");
    solo = makeKey(*this, keys, "S", "Solo this lane");
    rev = makeKey(*this, keys, {}, "Play this lane backwards", "reverse");
    clear = makeKey(*this, keys, {}, "Empty this lane", "x");
    for (auto* b : { mute, solo, rev })
    {
        b->setClickingTogglesState(true);
        b->onClick = [this] { push(); };
    }
    mute->getProperties().set(look::litColour, static_cast<juce::int64>(theme::cue.getARGB()));
    solo->getProperties().set(look::litColour, static_cast<juce::int64>(theme::play.getARGB()));
    clear->onClick = [this] { core.clearLayer(lane); };
    for (auto* s : { &gain, &pan })
    {
        s->setSliderStyle(juce::Slider::LinearHorizontal);
        s->setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        s->setColour(juce::Slider::trackColourId, colour.withAlpha(0.8f));
        s->onValueChange = [this] { push(); };
        addAndMakeVisible(s);
    }
    gain.setRange(-36.0, 6.0, 0.1);
    gain.setValue(0.0, juce::dontSendNotification);
    gain.setDoubleClickReturnValue(true, 0.0);
    gain.setTooltip("Lane level");
    pan.setRange(-1.0, 1.0, 0.01);
    pan.setValue(0.0, juce::dontSendNotification);
    pan.setDoubleClickReturnValue(true, 0.0);
    pan.setTooltip("Pan");
    addAndMakeVisible(transpose);
    transpose.setTooltip("Shift, semitones, on top of the key match");
    transpose.onStep = [this](int d) {
        semis = juce::jlimit(-24, 24, semis + (std::abs(d) >= 10 ? 12 * (d > 0 ? 1 : -1) : d));
        push();
    };
    refresh();
}

void LaneStrip::push()
{
    auto s = core.engine.settings(lane + 1);
    s.muted = mute->getToggleState();
    s.solo = solo->getToggleState();
    s.reverse = rev->getToggleState();
    s.gain = juce::Decibels::decibelsToGain(static_cast<float>(gain.getValue()), -36.0f);
    s.pan = static_cast<float>(pan.getValue());
    s.transpose = semis;
    s.sliceMutes = sliceMutes;
    core.engine.setSettings(lane + 1, s);
    wave.setSliceMutes(sliceMutes);
    wave.setReversed(s.reverse);
    tick();
    repaint();
}

void LaneStrip::refresh()
{
    const auto& row = core.layer(lane);
    if (row.id == shownId)
        return;
    shownId = row.id;
    const bool any = row.id != 0;
    for (auto* k : keys)
        k->setEnabled(any);
    gain.setEnabled(any);
    pan.setEnabled(any);
    transpose.setEnabled(any);
    if (any)
    {
        wave.setWave(core.db.wave(row.id), true);
        wave.setGrid(row.type == 2 && row.bars > 0 ? row.bars * 4.0 : 0.0, 4);
    }
    else
        wave.setWave({}, false);
    sliceMutes = 0;
    semis = 0;
    mute->setToggleState(false, juce::dontSendNotification);
    solo->setToggleState(false, juce::dontSendNotification);
    rev->setToggleState(false, juce::dontSendNotification);
    push();
}

void LaneStrip::tick()
{
    refresh();
    const bool playing = core.engine.isPlaying(lane + 1);
    wave.setPlayhead(core.layer(lane).id != 0 ? core.engine.position(lane + 1) : -1.0f, playing);
    transpose.setText((semis > 0 ? "+" : "") + juce::String(semis), semis != 0 ? theme::accent : theme::t1);
    transpose.setSmall("ST");
}

void LaneStrip::paint(juce::Graphics& g)
{
    const auto colour = theme::layerColour(lane);
    theme::paintModule(g, getLocalBounds().toFloat());
    auto head = getLocalBounds().reduced(10, 8).removeFromLeft(190);
    auto badge = head.removeFromTop(34).removeFromLeft(34).toFloat();
    g.setColour(colour.withAlpha(0.16f));
    g.fillRoundedRectangle(badge, 6.0f);
    g.setColour(colour);
    g.drawRoundedRectangle(badge.reduced(0.5f), 6.0f, 1.0f);
    g.setFont(theme::bold(16.0f));
    g.drawText(juce::String::charToString(static_cast<juce::juce_wchar>('A' + lane)), badge, juce::Justification::centred, false);
    const auto& row = core.layer(lane);
    auto text = getLocalBounds().reduced(10, 8).removeFromLeft(190).withTrimmedLeft(42).removeFromTop(34);
    g.setFont(theme::semiBold(12.0f));
    g.setColour(row.id != 0 ? theme::t1 : theme::t3);
    g.drawText(row.id != 0 ? row.name.upToLastOccurrenceOf(".", false, false) : juce::String("empty"), text.removeFromTop(17),
               juce::Justification::centredLeft, true);
    if (row.id != 0)
    {
        g.setFont(theme::medium(10.5f));
        g.setColour(theme::t2);
        juce::String info = row.type == 2 ? bpmText(row.bpm) + " BPM" : juce::String("one-shot");
        if (row.camelot.isNotEmpty())
            info << juce::String(juce::CharPointer_UTF8("  \xc2\xb7""  ")) << row.camelot << " " << rk::keyShortName(row.key);
        else if (row.rootMidi >= 0)
            info << juce::String(juce::CharPointer_UTF8("  \xc2\xb7""  ")) << noteText(row.rootMidi);
        g.drawText(info, text, juce::Justification::centredLeft, true);
    }
    paintCaption(g, gain.getBounds().withY(gain.getY() - 10).withHeight(10), "LEVEL");
    paintCaption(g, pan.getBounds().withY(pan.getY() - 10).withHeight(10), "PAN");
    paintCaption(g, transpose.getBounds().withY(transpose.getY() - 11).withHeight(10), "SHIFT");
    paintCaption(g, wave.getBounds().withY(wave.getY() - 11).withHeight(10), "CLICK A STEP TO MUTE IT", theme::t3);
}

void LaneStrip::resized()
{
    auto r = getLocalBounds().reduced(10, 8);
    auto head = r.removeFromLeft(190);
    head.removeFromTop(44);
    auto buttons = head.removeFromTop(theme::keyHeight);
    for (auto* b : { mute, solo, rev, clear })
    {
        b->setBounds(buttons.removeFromLeft(30));
        buttons.removeFromLeft(4);
    }
    head.removeFromTop(16);
    transpose.setBounds(head.removeFromTop(theme::keyHeight).withWidth(118));
    r.removeFromLeft(10);
    auto mix = r.removeFromRight(150);
    mix.removeFromTop(18);
    gain.setBounds(mix.removeFromTop(20));
    mix.removeFromTop(18);
    pan.setBounds(mix.removeFromTop(20));
    r.removeFromRight(10);
    r.removeFromTop(12);
    wave.setBounds(r);
}

// ---- View ------------------------------------------------------------------------------------------------------------
EditView::EditView(AppCore& c) : core(c)
{
    addAndMakeVisible(header);
    playAll = makeKey(header, keys, "PLAY", "Play the layers together, in time with the DAW (or the app's own clock)", "play");
    playAll->getProperties().set(look::litColour, static_cast<juce::int64>(theme::play.getARGB()));
    playAll->onClick = [this] {
        bool any = false;
        for (int i = 1; i < PlaybackEngine::numVoices; ++i)
            any = any || core.engine.isPlaying(i);
        if (any)
            core.stopLayers();
        else
            core.startLayers();
    };
    header.addAndMakeVisible(length);
    length.setTooltips({ "1 bar", "2 bars", "4 bars", "8 bars" });
    length.setSelected(juce::jlimit(0, 3, static_cast<int>(std::log2(juce::jmax(1, core.session.settings().layerBars)))));
    length.onChange = [this](int i) {
        core.session.settings().layerBars = 1 << i;
        core.session.settingsChanged();
    };
    for (auto* d : { &dragAll, &dragStems })
    {
        header.addAndMakeVisible(d);
        d->setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    }
    dragAll.label = "DRAG ALL";
    dragAll.setTooltip("Drag the layers' mix into your DAW, at the session tempo and key, as one WAV");
    dragAll.render = [this]() -> juce::StringArray {
        const auto f = core.renderLayersForDrag(false, nullptr);
        return f.existsAsFile() ? juce::StringArray { f.getFullPathName() } : juce::StringArray {};
    };
    dragStems.label = "STEMS";
    dragStems.setTooltip("Drag one WAV per lane into your DAW");
    dragStems.render = [this]() -> juce::StringArray {
        std::array<juce::File, 4> stems;
        const auto mix = core.renderLayersForDrag(true, &stems);
        juce::StringArray out;
        for (const auto& s : stems)
            if (s.existsAsFile())
                out.add(s.getFullPathName());
        mix.deleteFile();
        return out;
    };
    for (int i = 0; i < 4; ++i)
        addAndMakeVisible(lanes.add(new LaneStrip(core, i)));
    startTimerHz(30);
}

void EditView::refresh()
{
    for (auto* l : lanes)
        l->refresh();
}

void EditView::timerCallback()
{
    bool any = false, loaded = false;
    for (int i = 1; i < PlaybackEngine::numVoices; ++i)
    {
        any = any || core.engine.isPlaying(i);
        loaded = loaded || core.layer(i - 1).id != 0;
    }
    playAll->setToggleState(any, juce::dontSendNotification);
    playAll->getProperties().set(look::icon, any ? "stop" : "play");
    playAll->setButtonText(any ? "STOP" : "PLAY");
    playAll->setEnabled(loaded);
    dragAll.setEnabled(loaded);
    dragStems.setEnabled(loaded);
    for (auto* l : lanes)
        l->tick();
    const auto st = core.session.state();
    header.setTitle("LAYERS", bpmText(st.bpm) + " BPM" + (st.key >= 0 ? juce::String(juce::CharPointer_UTF8("  \xc2\xb7""  ")) + st.camelot + " " + st.keyName : juce::String()),
                    st.linked ? "LINK OUTPUTS A-D" : juce::String());
}

void EditView::paint(juce::Graphics& g)
{
    g.fillAll(theme::background);
}

void EditView::resized()
{
    auto r = getLocalBounds().reduced(6);
    header.setBounds(r.removeFromTop(92));
    auto h = header.content();
    dragStems.setBounds(h.removeFromRight(62));
    h.removeFromRight(6);
    dragAll.setBounds(h.removeFromRight(70));
    auto line = h.withTrimmedTop(h.getHeight() - theme::keyHeight);
    playAll->setBounds(line.removeFromLeft(84));
    line.removeFromLeft(16);
    length.setBounds(line.removeFromLeft(length.idealWidth() + 4).withSizeKeepingCentre(length.idealWidth() + 4, theme::keyHeight + 2));
    r.removeFromTop(6);
    const int laneH = (r.getHeight() - 18) / 4;
    for (auto* l : lanes)
    {
        l->setBounds(r.removeFromTop(laneH));
        r.removeFromTop(6);
    }
}
} // namespace nuvocrate
