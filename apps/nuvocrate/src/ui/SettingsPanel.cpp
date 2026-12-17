#include "SettingsPanel.h"

#include <nuvocrate/LinkProtocol.h>

namespace nuvocrate
{
namespace
{
const double rangeLows[] = { 70.0, 80.0, 88.0, 100.0 };
}

SettingsPanel::SettingsPanel(AppCore& c)
    : core(c), audio(c.devices, 0, 0, 2, 2, false, false, true, false)
{
    folderList.setModel(this);
    folderList.setRowHeight(24);
    folderList.setOutlineThickness(0);
    addAndMakeVisible(folderList);
    addFolder = makeKey(*this, keys, "FOLDER", "Add a folder of samples", "plus");
    removeFolder = makeKey(*this, keys, "REMOVE", "Forget the selected folder's samples (the files stay)");
    rescan = makeKey(*this, keys, "RESCAN NOW", "Look for new, changed and missing files now");
    addFolder->onClick = [this] {
        chooser = std::make_unique<juce::FileChooser>("Add a sample folder", juce::File::getSpecialLocation(juce::File::userMusicDirectory));
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this](const juce::FileChooser& fc) {
            if (fc.getResult().isDirectory())
                core.scanner.addRoot(fc.getResult());
            refresh();
        });
    };
    removeFolder->onClick = [this] {
        const int row = folderList.getSelectedRow();
        if (row >= 0 && row < static_cast<int>(roots.size()))
            core.db.removeRoot(roots[static_cast<std::size_t>(row)].id);
        refresh();
    };
    rescan->onClick = [this] {
        core.scanner.rescanNow();
        wasScanning = true;
        timerCallback();
    };
    startTimerHz(5);

    addAndMakeVisible(range);
    range.setTooltips({ "Slow music: hip hop, downtempo", "", "The default: house, techno, most loops", "Fast music: drum & bass, footwork" });
    for (int i = 0; i < 4; ++i)
        if (std::abs(rangeLows[i] - core.session.settings().tempoRangeLow) < 0.5)
            range.setSelected(i);
    range.onChange = [this](int i) {
        core.session.settings().tempoRangeLow = rangeLows[i];
        core.session.settingsChanged();
        core.scanner.setTempoRangeLow(rangeLows[i]);
    };

    chooseDrag = makeKey(*this, keys, "CHOOSE...", "Where DRAG puts the WAVs it renders");
    chooseDrag->onClick = [this] {
        chooser = std::make_unique<juce::FileChooser>("Where should DRAG put its renders?", core.renderFolder());
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this](const juce::FileChooser& fc) {
            if (fc.getResult().isDirectory())
            {
                core.session.settings().dragFolder = fc.getResult();
                core.session.settingsChanged();
            }
            repaint();
        });
    };
    clearCache = makeKey(*this, keys, "CLEAR RENDERS", "Delete the WAVs DRAG made (in the folder above). Clips already in your DAW's project folder are not touched.");
    clearCache->onClick = [this] { core.clearRenderCache(); };
    exportJson = makeKey(*this, keys, "EXPORT LIBRARY...", "Write the library's readings, tags and ratings to a JSON file");
    exportJson->onClick = [this] {
        chooser = std::make_unique<juce::FileChooser>("Export the library", juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("NuvoCrate library.json"), "*.json");
        chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [this](const juce::FileChooser& fc) {
            if (fc.getResult() != juce::File())
                core.db.exportJson(fc.getResult());
        });
    };
    editTags = makeKey(*this, keys, "EDIT WORDS...", "Open the tag dictionary (a JSON file) in your text editor: your own words, renames and removals");
    editTags->onClick = [this] {
        if (! core.tagDictionaryFile().existsAsFile())
            core.reloadTagDictionary(); // writes the starter file
        if (! core.tagDictionaryFile().startAsProcess())
            core.tagDictionaryFile().revealToUser();
    };
    reloadTags = makeKey(*this, keys, "RELOAD", "Read the tag dictionary again after editing it; the library is tagged again from the names");
    reloadTags->onClick = [this] {
        const auto error = core.reloadTagDictionary();
        tagStatus = error.isNotEmpty() ? error
                    : core.db.autoTagsStale() ? juce::String("Read. Tagging the library again from the names...")
                                              : juce::String("Read. No tags changed.");
        repaint(tagsArea);
    };
    monitor = makeKey(*this, keys, "HEAR IN APP TOO", "While linked, also play the preview through this app's own audio device (it normally goes only to the DAW)");
    monitor->setClickingTogglesState(true);
    monitor->setToggleState(core.session.settings().monitorInApp, juce::dontSendNotification);
    monitor->onClick = [this] {
        core.session.settings().monitorInApp = monitor->getToggleState();
        core.session.settingsChanged();
    };
    levelMatch = makeKey(*this, keys, "LEVEL MATCH", "Play every sample at about the same loudness, so you choose by sound and not by level. Dragged files keep their own level.");
    levelMatch->setClickingTogglesState(true);
    levelMatch->setToggleState(core.session.settings().levelMatch, juce::dontSendNotification);
    levelMatch->onClick = [this] {
        core.session.settings().levelMatch = levelMatch->getToggleState();
        core.session.settingsChanged();
    };
    firstSound = makeKey(*this, keys, "START AT SOUND", "One-shots start at their first sound, skipping any silence before it (also in what DRAG renders, so the hit lands on the grid). Loops always start on the bar.");
    firstSound->setClickingTogglesState(true);
    firstSound->setToggleState(core.session.settings().startAtFirstSound, juce::dontSendNotification);
    firstSound->onClick = [this] {
        core.session.settings().startAtFirstSound = firstSound->getToggleState();
        core.session.settingsChanged();
    };
    addAndMakeVisible(lookTray);
    lookTray.setTooltips({ "Greys only: what is lit or playing reads by brightness", "NuvoDeck's look", "Dark violet with glowing colours" });
    lookTray.setSelected(core.session.settings().look);
    lookTray.onChange = [this](int i) {
        core.session.settings().look = i;
        core.session.settingsChanged();
        applyLookEverywhere(i);
    };
    addAndMakeVisible(audio);
    refresh();
    setSize(760, 740);
}

void SettingsPanel::refresh()
{
    roots = core.db.roots();
    folderList.updateContent();
    folderList.repaint();
}

void SettingsPanel::paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool selected)
{
    if (row < 0 || row >= static_cast<int>(roots.size()))
        return;
    const auto& r = roots[static_cast<std::size_t>(row)];
    if (selected)
    {
        g.setColour(theme::selected);
        g.fillRoundedRectangle(juce::Rectangle<float>(0, 1, static_cast<float>(w), static_cast<float>(h - 2)), 4.0f);
    }
    auto area = juce::Rectangle<int>(8, 0, w - 16, h);
    g.setFont(theme::medium(10.0f));
    g.setColour(theme::t3);
    g.drawText(r.online ? juce::String(r.count) + " samples" : juce::String("offline"), area.removeFromRight(100), juce::Justification::centredRight, false);
    g.setFont(theme::medium(12.0f));
    g.setColour(r.online ? theme::t1 : theme::t3);
    g.drawText(r.online ? r.folder.getFullPathName() : r.name + "  (drive not connected)", area, juce::Justification::centredLeft, true);
}

void SettingsPanel::paint(juce::Graphics& g)
{
    g.fillAll(theme::background);
    for (auto [area, title, sub] : { std::tuple { foldersArea, "FOLDERS", "read only: NuvoCrate never moves, renames or changes your files" },
                                     std::tuple { audioArea, "AUDIO", "the app's own output: used when no DAW is linked" },
                                     std::tuple { analysisArea, "ANALYSIS", "the tempo range loops are read in (a loop at 70 can also be 140)" },
                                     std::tuple { previewArea, "PREVIEW", "how samples play while you browse" },
                                     std::tuple { lookArea, "LOOK", "the app's colours" },
                                     std::tuple { renderArea, "RENDERS", "" },
                                     std::tuple { tagsArea, "TAGS", "words in file and folder names give tags; yours are never changed" },
                                     std::tuple { linkArea, "LINK", "" } })
    {
        theme::paintModule(g, area.toFloat());
        theme::paintModuleTitle(g, area.reduced(8, 0).withTrimmedTop(6).withHeight(13), title, sub);
    }
    g.setFont(theme::medium(11.0f));
    g.setColour(theme::t2);
    g.drawText(core.renderFolder().getFullPathName(), renderArea.reduced(10, 0).withTrimmedTop(26).withHeight(20), juce::Justification::centredLeft, true);
    {
        auto line = tagsArea.reduced(10, 0).withTrimmedTop(26).withHeight(theme::keyHeight).withTrimmedRight(190);
        const auto text = tagStatus.isNotEmpty() ? tagStatus
                          : core.db.autoTagsStale() ? juce::String("Tagging the library from the names...")
                                                    : core.tagDictionaryFile().getFullPathName();
        g.drawText(text, line, juce::Justification::centredLeft, true);
    }
    const auto st = core.session.state();
    juce::String linkText = core.link.isListening() ? "Listening on 127.0.0.1:" + juce::String(link::defaultPort) + ". " : "Couldn't open the local port (another NuvoCrate running?). ";
    const auto inst = core.link.instances();
    linkText << (inst.empty() ? juce::String("No NuvoCrate Link in a DAW yet: put it on the master bus.")
                              : juce::String(static_cast<int>(inst.size())) + " Link instance" + (inst.size() == 1 ? "" : "s") + (st.linked ? ", session in " + st.host : juce::String()));
    g.drawText(linkText, linkArea.reduced(10, 0).withTrimmedTop(26).withHeight(20).withTrimmedRight(140), juce::Justification::centredLeft, true);
    {
        const auto rep = core.scanner.lastReport();
        const bool busy = core.scanner.rescanPending();
        g.setFont(theme::medium(10.5f));
        g.setColour(! busy && ! rep.offline.isEmpty() ? theme::rec : theme::t2);
        g.drawFittedText(scanSummary(), scanStatusArea, juce::Justification::centredRight, 2, 0.9f);
    }
    g.setFont(theme::body(10.0f));
    g.setColour(theme::t3);
    g.drawText(juce::String(NC_PRODUCT_NAME) + " " + NC_VERSION_STRING + juce::String(juce::CharPointer_UTF8("  \xc2\xb7""  AGPL-3.0  \xc2\xb7""  library: ")) + juce::String(core.db.countAll()) + " samples",
               getLocalBounds().removeFromBottom(22).reduced(12, 0), juce::Justification::centredLeft, true);
}

juce::String SettingsPanel::scanSummary() const
{
    if (core.scanner.rescanPending())
    {
        const auto p = core.scanner.progress();
        return "Scanning " + (p.currentFolder.isNotEmpty() ? p.currentFolder : juce::String("...")) + "";
    }
    const auto rep = core.scanner.lastReport();
    if (! rep.done)
        return "Not scanned yet";
    juce::String s = "Last scan " + rep.finished.toString(false, true, true, true) + ": " + juce::String(rep.files) + " files in "
                     + juce::String(rep.folders) + " folder" + (rep.folders == 1 ? "" : "s") + ", ";
    if (rep.added + rep.changed + rep.missing + rep.reappeared + rep.moved == 0)
        s << "nothing new";
    else
    {
        juce::StringArray parts;
        if (rep.added > 0) parts.add(juce::String(rep.added) + " new");
        if (rep.changed > 0) parts.add(juce::String(rep.changed) + " changed");
        if (rep.missing > 0) parts.add(juce::String(rep.missing) + " missing");
        if (rep.reappeared > 0) parts.add(juce::String(rep.reappeared) + " back");
        if (rep.moved > 0) parts.add(juce::String(rep.moved) + " moved or renamed");
        s << parts.joinIntoString(", ");
    }
    s << " (" << juce::String(rep.seconds, rep.seconds < 10 ? 2 : 0) << " s)";
    if (! rep.offline.isEmpty())
        s << ". Not reachable: " << rep.offline.joinIntoString(", ");
    const int pending = core.db.countPending();
    if (pending > 0)
        s << ". Analysing " << juce::String(pending);
    return s;
}

void SettingsPanel::timerCallback()
{
    const bool busy = core.scanner.rescanPending();
    rescan->setButtonText(busy ? "SCANNING..." : "RESCAN NOW");
    rescan->setEnabled(! busy);
    if (wasScanning && ! busy)
        refresh(); // folder counts
    wasScanning = busy;
    repaint(scanStatusArea);
    if (tagStatus.startsWith("Read. Tagging") && ! core.db.autoTagsStale())
        tagStatus = "Read. The library is tagged with the new words.";
    repaint(tagsArea);
}

void SettingsPanel::resized()
{
    auto r = getLocalBounds().reduced(8);
    r.removeFromBottom(18);
    foldersArea = r.removeFromTop(190);
    {
        auto c = foldersArea.reduced(8, 0).withTrimmedTop(24).withTrimmedBottom(8);
        auto buttons = c.removeFromBottom(theme::keyHeight);
        addFolder->setBounds(buttons.removeFromLeft(90));
        buttons.removeFromLeft(4);
        removeFolder->setBounds(buttons.removeFromLeft(80));
        rescan->setBounds(buttons.removeFromRight(110));
        buttons.removeFromRight(8);
        buttons.removeFromLeft(8);
        scanStatusArea = buttons;
        c.removeFromBottom(6);
        folderList.setBounds(c);
    }
    r.removeFromTop(6);
    auto row = r.removeFromTop(64);
    analysisArea = row.removeFromLeft(row.getWidth() / 2 - 3);
    row.removeFromLeft(6);
    linkArea = row;
    range.setBounds(analysisArea.reduced(8, 0).withTrimmedTop(26).withHeight(theme::keyHeight + 2).withWidth(range.idealWidth() + 4));
    monitor->setBounds(linkArea.reduced(8, 0).withTrimmedTop(26).withHeight(theme::keyHeight).removeFromRight(130));
    r.removeFromTop(6);
    {
        auto row2 = r.removeFromTop(64);
        previewArea = row2.removeFromLeft(row2.getWidth() / 2 - 3);
        row2.removeFromLeft(6);
        lookArea = row2;
        lookTray.setBounds(lookArea.reduced(8, 0).withTrimmedTop(26).withHeight(theme::keyHeight + 2).withWidth(lookTray.idealWidth() + 4));
    }
    {
        auto c = previewArea.reduced(8, 0).withTrimmedTop(26).withHeight(theme::keyHeight);
        levelMatch->setBounds(c.removeFromLeft(110));
        c.removeFromLeft(4);
        firstSound->setBounds(c.removeFromLeft(130));
    }
    r.removeFromTop(6);
    renderArea = r.removeFromTop(84);
    {
        auto c = renderArea.reduced(8, 0).withTrimmedTop(50).withHeight(theme::keyHeight);
        chooseDrag->setBounds(c.removeFromLeft(90));
        c.removeFromLeft(4);
        clearCache->setBounds(c.removeFromLeft(120));
        exportJson->setBounds(c.removeFromRight(140));
    }
    r.removeFromTop(6);
    tagsArea = r.removeFromTop(64);
    {
        auto c = tagsArea.reduced(8, 0).withTrimmedTop(26).withHeight(theme::keyHeight);
        reloadTags->setBounds(c.removeFromRight(70));
        c.removeFromRight(4);
        editTags->setBounds(c.removeFromRight(110));
    }
    r.removeFromTop(6);
    audioArea = r;
    audio.setBounds(audioArea.reduced(8, 0).withTrimmedTop(24));
}

void SettingsPanel::show(AppCore& core, juce::Component* parent)
{
    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned(new SettingsPanel(core));
    o.dialogTitle = "NuvoCrate settings";
    o.dialogBackgroundColour = theme::background;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = false;
    o.componentToCentreAround = parent;
    o.launchAsync();
}
} // namespace nuvocrate
