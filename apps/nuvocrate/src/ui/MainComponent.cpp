#include "MainComponent.h"

#include "SettingsPanel.h"

namespace nuvocrate
{
namespace
{
// The saved look, applied before the look-and-feel and the views are built (they read the theme as they are made).
AppCore& withSavedLook(AppCore& c)
{
    theme::applyLook(c.session.settings().look);
    return c;
}
} // namespace

MainComponent::MainComponent(AppCore& c) : core(withSavedLook(c)), top(c), browse(c), edit(c)
{
    juce::LookAndFeel::setDefaultLookAndFeel(&lookAndFeel);
    setLookAndFeel(&lookAndFeel);
    addAndMakeVisible(top);
    addAndMakeVisible(browse);
    addChildComponent(edit);
    top.onView = [this](int v) { setView(v); };
    top.onSettings = [this] { SettingsPanel::show(core, this); };
    core.onPlayersChanged = [this] {
        edit.refresh();
        browse.results.repaintPlaying();
    };
    setWantsKeyboardFocus(true);
    setSize(1440, 860);
}

MainComponent::~MainComponent()
{
    core.onPlayersChanged = nullptr;
    browse.saveFilter();
    core.session.saveSettings();
    setLookAndFeel(nullptr);
    juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
}

void MainComponent::setView(int v)
{
    view = v;
    top.setView(v);
    browse.setVisible(v == 0);
    edit.setVisible(v == 1);
    if (v == 1)
        edit.refresh();
    else
        browse.results.focusTable();
}

void MainComponent::paint(juce::Graphics& g) { g.fillAll(theme::background); }

void MainComponent::resized()
{
    auto r = getLocalBounds();
    top.setBounds(r.removeFromTop(50));
    browse.setBounds(r);
    edit.setBounds(r);
}

bool MainComponent::keyPressed(const juce::KeyPress& k)
{
    if (k == juce::KeyPress::tabKey && k.getModifiers().isCtrlDown())
    {
        setView(1 - view);
        return true;
    }
    if (k == juce::KeyPress('f', juce::ModifierKeys::ctrlModifier, 0))
    {
        setView(0);
        browse.find.grabKeyboardFocus();
        return true;
    }
    if (k == juce::KeyPress::escapeKey)
    {
        core.stopPreview();
        core.stopLayers();
        return true;
    }
    return false;
}

bool MainComponent::isInterestedInFileDrag(const juce::StringArray& files)
{
    for (const auto& f : files)
        if (juce::File(f).isDirectory())
            return true;
    return false;
}

void MainComponent::filesDropped(const juce::StringArray& files, int, int)
{
    juce::int64 last = 0;
    for (const auto& f : files)
        if (juce::File(f).isDirectory())
            last = core.scanner.addRoot(juce::File(f));
    if (last != 0)
        browse.selectSource(Filter::Source::root, last);
}
} // namespace nuvocrate
