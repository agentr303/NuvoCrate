#include "TopBar.h"

#include <nuvo/analysis/rk/KeyTypes.h>

namespace nuvocrate
{
void showKeyPicker(juce::Component& target, int current, bool allowNone, const juce::String& noneText, std::function<void(int)> done)
{
    juce::PopupMenu m;
    if (allowNone)
        m.addItem(1000, noneText, true, current < 0);
    m.addSeparator();
    // Camelot order: 1A..12A with their relative majors beside.
    juce::PopupMenu minor, major;
    for (int n = 1; n <= 12; ++n)
        for (int k = 0; k < 24; ++k)
        {
            const auto mk = rk::toMusicalKey(k);
            if (mk.camelotNumber() != n)
                continue;
            const auto label = mk.camelot() + "   " + rk::keyLongName(k);
            (mk.minor ? minor : major).addItem(k + 1, label, true, k == current);
        }
    m.addSubMenu("Minor keys", minor);
    m.addSubMenu("Major keys", major);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&target), [done](int r) {
        if (r == 0)
            done(-2);
        else if (r == 1000)
            done(-1);
        else
            done(r - 1);
    });
}

TopBar::TopBar(AppCore& c) : core(c)
{
    addAndMakeVisible(views);
    views.onChange = [this](int v) {
        if (onView)
            onView(v);
    };
    for (auto* w : { &linkWell, &tempoWell, &transportWell, &keyWell })
        addAndMakeVisible(w);
    linkWell.setTooltip("NuvoCrate Link: the DAW this app plays into. Put NuvoCrate Link on the master bus.");
    tempoWell.setBig(true);
    tempoWell.setTooltip("Session tempo. From the DAW while linked; set it here when not. Shift: steps of 10.");
    tempoWell.onStep = [this](int d) {
        if (core.session.state().linked)
            return;
        auto& s = core.session.settings();
        s.bpm = juce::jlimit(20.0, 999.0, std::round(s.bpm) + d);
        core.session.settingsChanged();
    };
    tempoWell.onDrag = tempoWell.onStep;
    keyWell.setTooltip("Session key and where it comes from. Click and type a key (Am, F#m, Eb, 8A); "
                       "empty: back to the DAW's key, or no key. Right-click for more.");
    keyWell.setLeftAligned(true);
    keyWell.onClick = [this] { typeKey(); };
    keyWell.onMenu = [this] { showKeyMenu(); };
    keyWell.setMouseCursor(juce::MouseCursor::PointingHandCursor);

    sync = makeKey(*this, keys, "SYNC", "Play loops at the session tempo");
    follow = makeKey(*this, keys, "KEY", "Shift samples that don't fit into the session key");
    settings = makeKey(*this, keys, {}, "Settings: folders, audio, analysis", "gear");
    sync->setClickingTogglesState(true);
    follow->setClickingTogglesState(true);
    sync->onClick = [this] {
        core.session.settings().syncTempo = sync->getToggleState();
        core.session.settingsChanged();
    };
    follow->onClick = [this] {
        core.session.settings().followKey = follow->getToggleState();
        core.session.settingsChanged();
    };
    settings->onClick = [this] {
        if (onSettings)
            onSettings();
    };
    addAndMakeVisible(quant);
    quant.setTooltips({ "Start a preview at once", "Start on the next beat", "Start on the next bar" });
    quant.onChange = [this](int q) {
        core.session.settings().quantise = q;
        core.session.settingsChanged();
    };
    captions = { { &linkWell, "DAW" }, { &tempoWell, "TEMPO" }, { &transportWell, "TRANSPORT" }, { &keyWell, "SESSION KEY" },
                 { sync, "FOLLOW" }, { &quant, "START" } };
    timerCallback();
    startTimerHz(20);
}

void TopBar::typeKey()
{
    const bool linked = core.session.state().linked;
    const auto& s = core.session.settings();
    const int current = linked ? s.pinnedKey : s.key;
    keyWell.beginEdit(current >= 0 ? rk::keyShortName(current) : juce::String(),
                      linked ? "Type a key to pin (Am, 8A)" : "Type a key (Am, F#m, 8A)", [this, linked](const juce::String& text) {
                          const auto k = parseTypedKey(text);
                          if (! k)
                              return false;
                          auto& set = core.session.settings();
                          (linked ? set.pinnedKey : set.key) = *k;
                          core.session.settingsChanged();
                          return true;
                      });
}

void TopBar::showKeyMenu()
{
    const auto st = core.session.state();
    juce::PopupMenu m;
    m.addSectionHeader(st.linked ? "Key from the DAW: " + (st.keySource == "pinned" ? juce::String("(pinned here)") : st.keySource.toUpperCase())
                                 : "No DAW linked: the app's own key");
    m.addItem(1, st.linked ? "Pin a key here (overrides the DAW)..." : "Set the key...");
    m.addItem(2, "Unpin", core.session.settings().pinnedKey >= 0);
    m.addItem(3, "No key (don't shift samples)", ! st.linked && core.session.settings().key >= 0);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&keyWell), [this, linked = st.linked](int r) {
        auto& s = core.session.settings();
        if (r == 1)
            showKeyPicker(keyWell, linked ? s.pinnedKey : s.key, false, {}, [this, linked](int k) {
                if (k < -1)
                    return;
                auto& st2 = core.session.settings();
                (linked ? st2.pinnedKey : st2.key) = k;
                core.session.settingsChanged();
            });
        else if (r == 2)
        {
            s.pinnedKey = -1;
            core.session.settingsChanged();
        }
        else if (r == 3)
        {
            s.key = -1;
            core.session.settingsChanged();
        }
    });
}

void TopBar::timerCallback()
{
    const auto st = core.session.state();
    const auto& set = core.session.settings();
    if (st.linked)
    {
        linkWell.setLeading(theme::play);
        linkWell.setText(st.host.isNotEmpty() ? st.host : juce::String("DAW"), theme::t1);
        linkWell.setSmall(st.track);
    }
    else
    {
        linkWell.setLeading(theme::t3);
        linkWell.setText("NO DAW", theme::t3);
        linkWell.setSmall(core.link.wasStarted() && ! core.link.isListening() ? juce::String("port busy") : juce::String());
    }
    tempoWell.setText(juce::String(st.bpm, 2).trimCharactersAtEnd("0").trimCharactersAtEnd("."), st.linked ? theme::accent : theme::t1);
    tempoWell.setSmall("BPM");
    if (st.linked)
    {
        const int beat = static_cast<int>(std::floor(st.beat + 1.0e-6));
        const auto bb = juce::String(beat / juce::jmax(1, st.numerator) + 1) + "." + juce::String(beat % juce::jmax(1, st.numerator) + 1);
        transportWell.setLeading(st.playing ? theme::play : theme::t3);
        transportWell.setText(st.playing ? bb : juce::String("STOPPED"), st.playing ? theme::t1 : theme::t2);
        transportWell.setSmall(st.nonRealtime ? juce::String("OFFLINE") : juce::String());
    }
    else
    {
        transportWell.setLeading(juce::Colours::transparentBlack);
        transportWell.setText("FREE", theme::t2);
        transportWell.setSmall({});
    }
    if (st.key >= 0)
    {
        keyWell.setText(st.camelot + "  " + st.keyName, theme::t1);
        keyWell.setSmall(st.keySource.toUpperCase());
    }
    else
    {
        keyWell.setText("NO KEY", theme::t3);
        keyWell.setSmall(st.linked ? "LISTENING" : "");
    }
    sync->setToggleState(set.syncTempo, juce::dontSendNotification);
    follow->setToggleState(set.followKey, juce::dontSendNotification);
    if (quant.selected() != set.quantise)
        quant.setSelected(set.quantise);
}

void TopBar::paint(juce::Graphics& g)
{
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xff262626), 0, 0, juce::Colour(0xff1f1f1f), 0, static_cast<float>(getHeight()), false));
    g.fillAll();
    g.setColour(juce::Colour(0xff0b0b0b));
    g.drawHorizontalLine(getHeight() - 1, 0, static_cast<float>(getWidth()));
    // Wordmark, NuvoDeck's way: wide-spaced capitals, the product's own word bright.
    auto word = juce::Rectangle<int>(14, 0, 170, getHeight());
    g.setFont(theme::font(theme::regularFace(), 16.0f, 0.32f));
    g.setColour(theme::t2);
    g.drawText("NUVO", word, juce::Justification::centredLeft, false);
    const int nw = juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), "NUVO");
    g.setFont(theme::font(theme::semiBoldFace(), 16.0f, 0.32f));
    g.setColour(theme::t1);
    g.drawText("CRATE", word.withTrimmedLeft(nw + 2), juce::Justification::centredLeft, false);
    for (const auto& c : captions)
        paintCaption(g, c.c->getBounds().withY(c.c->getY() - 11).withHeight(10), c.text);
}

void TopBar::resized()
{
    auto r = getLocalBounds().reduced(10, 0);
    r.removeFromLeft(176);
    const int y = 17, h = theme::keyHeight;
    views.setBounds(r.removeFromLeft(views.idealWidth() + 4).withY(y - 1).withHeight(h + 2));
    r.removeFromLeft(18);
    settings->setBounds(r.removeFromRight(30).withY(y).withHeight(h));
    r.removeFromRight(12);
    quant.setBounds(r.removeFromRight(quant.idealWidth() + 4).withY(y - 1).withHeight(h + 2));
    r.removeFromRight(10);
    follow->setBounds(r.removeFromRight(46).withY(y).withHeight(h));
    r.removeFromRight(4);
    sync->setBounds(r.removeFromRight(52).withY(y).withHeight(h));
    r.removeFromRight(18);
    linkWell.setBounds(r.removeFromLeft(juce::jmin(200, r.getWidth() / 4)).withY(y).withHeight(h));
    r.removeFromLeft(8);
    tempoWell.setBounds(r.removeFromLeft(150).withY(y).withHeight(h));
    r.removeFromLeft(8);
    transportWell.setBounds(r.removeFromLeft(100).withY(y).withHeight(h));
    r.removeFromLeft(8);
    keyWell.setBounds(r.removeFromLeft(juce::jmin(240, r.getWidth())).withY(y).withHeight(h));
}
} // namespace nuvocrate
