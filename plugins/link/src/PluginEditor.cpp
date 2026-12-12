#include "PluginEditor.h"

#include <nuvo/analysis/rk/KeyTypes.h>

namespace nuvocrate
{
namespace
{
const juce::String dotSep = juce::String(juce::CharPointer_UTF8("  \xc2\xb7  "));
}

LinkEditor::LinkEditor(LinkProcessor& p) : juce::AudioProcessorEditor(p), processor(p)
{
    setLookAndFeel(&lookAndFeel);
    openApp = makeKey(*this, keys, "OPEN APP", "Start NuvoCrate", "link");
    openApp->onClick = [] { LinkProcessor::openApp(); };
    for (auto* w : { &status, &tempo, &position, &keyWell })
        addAndMakeVisible(w);
    status.setLeftAligned(true);
    tempo.setBig(true);
    keyWell.setBig(true);
    keyWell.setLeftAligned(true);
    keyWell.setTooltip("The session key this instance gives the app. Click and type a key (Am, F#m, Eb, 8A) to set it by hand.");
    keyWell.onClick = [this] { typeManualKey(); };
    keyWell.onMenu = [this] { pickManualKey(); };
    keyWell.setMouseCursor(juce::MouseCursor::IBeamCursor);
    lock = makeKey(*this, keys, {}, "Hold the current key (stop listening for changes)", "lockOpen");
    lock->setClickingTogglesState(true);
    lock->onClick = [this] { update([this](auto& s) { s.locked = lock->getToggleState(); }); };

    addAndMakeVisible(source);
    source.setTooltips({ "Listen to this track (put it on the master bus) and work the key out",
                         "Read the key from the track's name (\"Bass Am\", \"8A\")", "Pick the key yourself" });
    source.onChange = [this](int i) {
        const juce::String names[] = { link::keySources::listen, link::keySources::trackName, link::keySources::manual };
        update([&](auto& s) { s.keySource = names[i]; });
        if (i == 2 && processor.settings().manualKey < 0)
            typeManualKey();
    };
    addAndMakeVisible(role);
    role.setTooltips({ "This instance's DAW drives the app: tempo, transport, key. One per project.",
                       "Only plays a layer or the mix into this track" });
    role.onChange = [this](int i) { update([i](auto& s) { s.role = i == 0 ? link::roles::session : link::roles::output; }); };
    addAndMakeVisible(output);
    output.setTooltips({ "Play the app's mix here", "Play layer A here", "Play layer B here", "Play layer C here", "Play layer D here" });
    output.onChange = [this](int i) { update([i](auto& s) { s.output = i; }); };
    aux = makeKey(*this, keys, "AUX", "Also send layers A-D to this plugin's four aux outputs (enable them in your DAW)");
    aux->setClickingTogglesState(true);
    aux->onClick = [this] { update([this](auto& s) { s.aux = aux->getToggleState(); }); };
    input = makeKey(*this, keys, "INPUT", "Pass this track's own audio through (on), or replace it with the app's (off)");
    input->setClickingTogglesState(true);
    input->getProperties().set(look::litColour, static_cast<juce::int64>(0xff555555));
    input->onClick = [this] { update([this](auto& s) { s.passInput = input->getToggleState(); }); };

    addAndMakeVisible(sync);
    sync.setTooltip("SYNC: moves NuvoCrate's audio against the DAW's beat, in ms. Late (it flams after the DAW's "
                    "metronome)? Turn it down. Click to type, right-click for presets; drag or step for 1 ms, shift for 10.");
    sync.onStep = [this](int d) {
        setSync(processor.settings().syncMs + juce::jlimit(-1, 1, d) * (std::abs(d) >= 10 ? 10.0 : 1.0));
    };
    sync.onClick = [this] { typeSync(); };
    sync.onMenu = [this] { syncMenu(); };

    setSize(580, 256);
    timerCallback();
    startTimerHz(24);
}

LinkEditor::~LinkEditor() { setLookAndFeel(nullptr); }

void LinkEditor::update(const std::function<void(LinkProcessor::Settings&)>& change)
{
    auto s = processor.settings();
    change(s);
    processor.setSettings(s);
    timerCallback();
}

void LinkEditor::typeManualKey()
{
    const auto s = processor.settings();
    const int current = s.keySource == link::keySources::manual ? s.manualKey : (st.key.tonic >= 0 ? rk::keyIndex(st.key.tonic, st.key.minor) : -1);
    keyWell.beginEdit(current >= 0 ? rk::keyShortName(current) : juce::String(), "Type a key (Am, F#m, 8A)", [this](const juce::String& text) {
        const auto k = parseTypedKey(text);
        if (! k || *k < 0)
            return false;
        setManualKey(*k);
        return true;
    });
}

// A key chosen by hand (typed or from the menu) is the session key from now on: SOURCE goes to MANUAL, and a held key
// is let go (LOCK would keep sending the old one).
void LinkEditor::setManualKey(int key)
{
    update([key](auto& s) {
        s.manualKey = key;
        s.keySource = link::keySources::manual;
        s.locked = false;
    });
}

void LinkEditor::setSync(double ms)
{
    update([ms](auto& s) { s.syncMs = juce::jlimit(-LinkProcessor::maxSyncMs, LinkProcessor::maxSyncMs, std::round(ms * 10.0) / 10.0); });
}

void LinkEditor::typeSync()
{
    sync.beginEdit(juce::String(processor.settings().syncMs, 1).trimCharactersAtEnd("0").trimCharactersAtEnd("."),
                   "ms, + later (-46, 12.5)", [this](const juce::String& text) {
                       const auto t = text.trim().replace(juce::CharPointer_UTF8("\xe2\x88\x92"), "-").removeCharacters("ms ");
                       if (t.isEmpty() || ! t.containsOnly("+-.0123456789"))
                           return false;
                       setSync(t.getDoubleValue());
                       return true;
                   });
}

void LinkEditor::syncMenu()
{
    const double rate = st.sampleRate > 0.0 ? st.sampleRate : 48000.0;
    const double latencyMs = st.latency * 1000.0 / rate;
    juce::PopupMenu m;
    m.addItem(1, "0 ms (the DAW compensates this plugin's latency)");
    m.addItem(2, juce::String(-latencyMs, 1) + " ms (the DAW ignores it: the stream is late by the latency)");
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&sync), [this, latencyMs](int r) {
        if (r == 1)
            setSync(0.0);
        else if (r == 2)
            setSync(-latencyMs);
    });
}

void LinkEditor::pickManualKey()
{
    juce::PopupMenu m, minor, major;
    const int current = processor.settings().manualKey;
    for (int n = 1; n <= 12; ++n)
        for (int k = 0; k < 24; ++k)
        {
            const auto mk = rk::toMusicalKey(k);
            if (mk.camelotNumber() == n)
                (mk.minor ? minor : major).addItem(k + 1, mk.camelot() + "   " + rk::keyLongName(k), true, k == current);
        }
    m.addSubMenu("Minor keys", minor);
    m.addSubMenu("Major keys", major);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&keyWell), [this](int r) {
        if (r > 0)
            setManualKey(r - 1);
    });
}

void LinkEditor::timerCallback()
{
    st = processor.status();
    const auto s = processor.settings();
    const bool linked = st.appRunning;
    if (! linked)
    {
        status.setLeading(theme::t3);
        status.setText("NuvoCrate is not running", theme::t2);
    }
    else if (st.session)
    {
        status.setLeading(theme::play);
        status.setText("Linked: session", theme::t1);
    }
    else
    {
        status.setLeading(theme::cue);
        status.setText("Linked: output only", theme::t1);
    }
    openApp->setToggleState(! linked, juce::dontSendNotification);
    openApp->setEnabled(! linked);

    tempo.setText(st.bpm > 0 ? juce::String(st.bpm, 2) : juce::String("-"), linked ? theme::accent : theme::t2);
    const int beat = static_cast<int>(std::floor(st.ppq + 1.0e-6));
    const int num = juce::jmax(1, st.numerator);
    position.setText(st.playing ? juce::String(beat / num + 1) + "." + juce::String(beat % num + 1) : juce::String("STOP"),
                     st.playing ? theme::t1 : theme::t3);
    if (st.key.isValid())
    {
        keyWell.setText(st.key.name, linked ? theme::accent : theme::t1);
        keyWell.setSmall(st.key.camelot);
    }
    else
    {
        keyWell.setText(s.keySource == link::keySources::listen ? "listening..." : s.keySource == link::keySources::manual ? "click, type a key" : "no key in name",
                        theme::t3);
        keyWell.setSmall({});
    }
    const int src = s.keySource == link::keySources::trackName ? 1 : s.keySource == link::keySources::manual ? 2 : 0;
    if (source.selected() != src)
        source.setSelected(src);
    const int r = st.session ? 0 : linked ? 1 : (s.role == link::roles::output ? 1 : s.role == link::roles::session ? 0 : -1);
    if (role.selected() != r)
        role.setSelected(r);
    if (output.selected() != s.output)
        output.setSelected(s.output);
    output.setLitColour(s.output == 0 ? theme::accent : theme::layerColour(s.output - 1));
    lock->setToggleState(s.locked, juce::dontSendNotification);
    if (const juce::String icon = s.locked ? "lock" : "lockOpen"; lock->getProperties()[look::icon].toString() != icon)
    {
        lock->getProperties().set(look::icon, icon);
        lock->setTooltip(s.locked ? "Locked: the key is held. Click to follow the source again."
                                  : "Hold the current key (stop listening for changes)");
        lock->repaint();
    }
    {
        const double ms = s.syncMs;
        const auto text = std::abs(ms) < 0.05 ? juce::String("0") : (ms > 0 ? "+" : juce::String(juce::CharPointer_UTF8("\xe2\x88\x92")))
                                                                         + juce::String(std::abs(ms), 1).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
        sync.setText(text, std::abs(ms) < 0.05 ? theme::t1 : theme::accent);
        sync.setSmall("MS");
    }
    aux->setToggleState(s.aux, juce::dontSendNotification);
    input->setToggleState(s.passInput, juce::dontSendNotification);
    repaint(ringArea);
    repaint(meterArea.getUnion(nowArea));
}

void LinkEditor::paint(juce::Graphics& g)
{
    g.fillAll(theme::background);
    // Wordmark.
    auto head = getLocalBounds().reduced(12, 0).removeFromTop(40);
    g.setFont(theme::font(theme::regularFace(), 13.0f, 0.28f));
    g.setColour(theme::t2);
    g.drawText("NUVO", head, juce::Justification::centredLeft, false);
    const int w1 = juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), "NUVO");
    g.setFont(theme::font(theme::semiBoldFace(), 13.0f, 0.28f));
    g.setColour(theme::t1);
    g.drawText("CRATE", head.withTrimmedLeft(w1 + 1), juce::Justification::centredLeft, false);
    const int w2 = juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), "CRATE");
    g.setFont(theme::font(theme::regularFace(), 13.0f, 0.28f));
    g.setColour(theme::t3);
    g.drawText("LINK", head.withTrimmedLeft(w1 + w2 + 10), juce::Justification::centredLeft, false);

    for (auto area : { left, right })
        theme::paintModule(g, area.toFloat());
    const auto cap = [&g](juce::Component& c, const juce::String& text) {
        g.setFont(theme::caption(8.5f));
        g.setColour(theme::t2);
        g.drawText(text, juce::Rectangle<int>(c.getX() - 52, c.getY(), 48, c.getHeight()), juce::Justification::centredLeft, false);
    };
    cap(tempo, "TEMPO");
    cap(keyWell, "KEY");
    cap(source, "SOURCE");
    cap(role, "ROLE");
    cap(output, "OUTPUT");
    cap(sync, "SYNC");

    // Confidence ring: how sure the key is (LISTEN fills it as it hears more).
    {
        const auto r = ringArea.toFloat().reduced(2.0f);
        const float v = st.key.isValid() ? static_cast<float>(st.key.confidence) : st.listenProgress * 0.3f;
        juce::Path back, arc;
        back.addCentredArc(r.getCentreX(), r.getCentreY(), r.getWidth() / 2 - 1.5f, r.getHeight() / 2 - 1.5f, 0, 0, juce::MathConstants<float>::twoPi, true);
        g.setColour(juce::Colour(0xff222222));
        g.strokePath(back, juce::PathStrokeType(3.0f));
        arc.addCentredArc(r.getCentreX(), r.getCentreY(), r.getWidth() / 2 - 1.5f, r.getHeight() / 2 - 1.5f, 0, 0, v * juce::MathConstants<float>::twoPi, true);
        g.setColour(theme::accent);
        g.strokePath(arc, juce::PathStrokeType(3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setFont(theme::bold(8.0f));
        g.setColour(theme::litText);
        g.drawText(juce::String(juce::roundToInt(v * 100)), r, juce::Justification::centred, false);
    }

    // Meter (what the app sends this instance) and now playing.
    {
        auto m = meterArea.toFloat();
        theme::paintWell(g, m, 3.0f);
        auto bars = m.reduced(3.0f);
        const float bw = (bars.getWidth() - 2.0f) / 2.0f;
        for (int c = 0; c < 2; ++c)
        {
            const float level = juce::jlimit(0.0f, 1.0f, (juce::Decibels::gainToDecibels(c == 0 ? st.levelL : st.levelR, -60.0f) + 60.0f) / 60.0f);
            auto b = juce::Rectangle<float>(bars.getX() + c * (bw + 2.0f), bars.getY(), bw, bars.getHeight());
            g.setColour(level > 0.98f ? theme::rec : theme::t2);
            g.fillRect(b.removeFromBottom(b.getHeight() * level));
        }
        auto t = nowArea;
        g.setFont(theme::semiBold(10.5f));
        g.setColour(theme::t1);
        juce::String now = st.appRunning ? (st.nowPlaying.isNotEmpty() ? st.nowPlaying : juce::String("Nothing playing")) : juce::String("Passing audio through");
        g.drawText(now, t.removeFromTop(t.getHeight() / 2), juce::Justification::bottomLeft, true);
        g.setFont(theme::medium(9.0f));
        juce::String info = st.appRunning ? "latency " + juce::String(st.latency) + " smp"
                                                + (st.sampleRate > 0.0 ? " (" + juce::String(st.latency * 1000.0 / st.sampleRate, 1) + " ms)" : juce::String())
                                          : juce::String("Open the app to preview");
        if (st.underruns > 0)
        {
            g.setColour(theme::rec);
            info << dotSep << juce::String(st.underruns) << " dropouts";
        }
        else
            g.setColour(theme::t3);
        if (st.nonRealtime)
            info << dotSep << "bouncing";
        g.drawText(info, t, juce::Justification::topLeft, true);
    }
}

void LinkEditor::resized()
{
    auto r = getLocalBounds().reduced(10, 0);
    auto head = r.removeFromTop(40);
    openApp->setBounds(head.removeFromRight(100).withSizeKeepingCentre(100, theme::keyHeight));
    head.removeFromRight(8);
    status.setBounds(head.removeFromRight(210).withSizeKeepingCentre(210, 24));
    r.removeFromBottom(10);
    left = r.removeFromLeft((r.getWidth() - 6) / 2);
    r.removeFromLeft(6);
    right = r;

    const int lineH = theme::keyHeight;
    auto l = left.reduced(10, 12).withTrimmedLeft(52);
    auto line = l.removeFromTop(lineH);
    tempo.setBounds(line.removeFromLeft(96));
    line.removeFromLeft(6);
    position.setBounds(line.removeFromLeft(70));
    l.removeFromTop(14);
    line = l.removeFromTop(lineH);
    lock->setBounds(line.removeFromRight(48));
    line.removeFromRight(6);
    ringArea = line.removeFromRight(lineH);
    line.removeFromRight(6);
    keyWell.setBounds(line);
    l.removeFromTop(14);
    line = l.removeFromTop(lineH + 2);
    source.setBounds(line.withWidth(juce::jmin(line.getWidth(), source.idealWidth() + 4)));
    l.removeFromTop(14);
    line = l.removeFromTop(lineH);
    sync.setBounds(line.removeFromLeft(118));

    auto rr = right.reduced(10, 12).withTrimmedLeft(52);
    line = rr.removeFromTop(lineH + 2);
    role.setBounds(line.withWidth(juce::jmin(line.getWidth(), role.idealWidth() + 4)));
    rr.removeFromTop(12);
    line = rr.removeFromTop(lineH + 2);
    aux->setBounds(line.removeFromRight(42).withSizeKeepingCentre(42, lineH));
    line.removeFromRight(6);
    output.setBounds(line);
    rr.removeFromTop(12);
    auto bottom = right.reduced(10, 12).removeFromBottom(lineH + 6);
    meterArea = bottom.removeFromLeft(16);
    bottom.removeFromLeft(8);
    input->setBounds(bottom.removeFromRight(58).withSizeKeepingCentre(58, lineH));
    bottom.removeFromRight(6);
    nowArea = bottom;
}
} // namespace nuvocrate
