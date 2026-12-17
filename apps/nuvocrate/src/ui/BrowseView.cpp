#include "BrowseView.h"

#include <nuvo/analysis/SampleAnalyzer.h>
#include <nuvo/analysis/rk/KeyTypes.h>

#include "TopBar.h"

namespace nuvocrate
{
juce::String bpmText(double bpm)
{
    if (bpm <= 0.0)
        return "-";
    return std::abs(bpm - std::round(bpm)) < 0.05 ? juce::String(juce::roundToInt(bpm)) : juce::String(bpm, 1);
}

juce::String noteText(double midi) { return midi < 0.0 ? juce::String("-") : nuvo::analysis::noteNameWithOctave(midi); }

namespace
{
enum Columns { colPlay = 1, colWave, colName, colType, colBpm, colKey, colBars, colTags, colEnergy, colRating };

juce::String typeText(const SampleRow& r)
{
    if (r.status == SampleStatus::pending)
        return "...";
    juce::String t = r.type == 2 ? "Loop" : r.type == 1 ? "One-shot" : "?";
    return t;
}

// The type tray reads ALL | LOOPS | ONE-SHOTS (0, 1, 2), while SampleFilter::type is 0 all, 1 one-shots, 2 loops.
// Swapping 1 and 2 maps either way.
int trayToFilterType(int t) { return t == 1 ? 2 : t == 2 ? 1 : t; }

const char* kindNames[] ={ "", "drums", "tonal", "fx", "vocal" };

// Collections a sample can be put in by hand (a smart one fills itself).
std::vector<Collection> plainCollections(LibraryDatabase& db)
{
    auto all = db.collections();
    all.erase(std::remove_if(all.begin(), all.end(), [](const Collection& c) { return c.smartQuery.isNotEmpty(); }), all.end());
    return all;
}

void stars(juce::Graphics& g, juce::Rectangle<float> r, int rating, juce::Colour on, juce::Colour off)
{
    const float w = r.getHeight();
    for (int i = 0; i < 5; ++i)
        drawIcon(g, i < rating ? "starOn" : "star", juce::Rectangle<float>(r.getX() + i * (w + 1.0f), r.getY(), w, w),
                 i < rating ? on : off);
}
} // namespace

// ======================================================================================================================
// Sources
// ======================================================================================================================
SourcesPanel::SourcesPanel(BrowseView& o) : Module("SOURCES"), owner(o)
{
    list.setModel(this);
    list.setRowHeight(24);
    list.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    list.setOutlineThickness(0);
    addAndMakeVisible(list);
    addFolderKey = makeKey(*this, keys, "FOLDER", "Add a folder of samples to the library (read only: files are never moved)", "plus");
    newCollection = makeKey(*this, keys, "COLLECTION", "A new, empty collection", "plus");
    addFolderKey->onClick = [this] { addFolder(); };
    newCollection->onClick = [this] {
        auto* w = new juce::AlertWindow("New collection", {}, juce::MessageBoxIconType::NoIcon);
        w->addTextEditor("name", "Collection " + juce::String(owner.core.db.collections().size() + 1));
        w->addButton("Create", 1, juce::KeyPress(juce::KeyPress::returnKey));
        w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        w->enterModalState(true, juce::ModalCallbackFunction::create([this, w](int r) {
            if (r == 1 && w->getTextEditorContents("name").trim().isNotEmpty())
                owner.core.db.createCollection(w->getTextEditorContents("name").trim(), theme::layerColour(static_cast<int>(owner.core.db.collections().size())).getARGB());
            refresh();
        }), true);
    };
    refresh();
}

void SourcesPanel::addFolder()
{
    chooser = std::make_unique<juce::FileChooser>("Add a sample folder", juce::File::getSpecialLocation(juce::File::userMusicDirectory));
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this](const juce::FileChooser& fc) {
        const auto f = fc.getResult();
        if (f.isDirectory())
        {
            const auto id = owner.core.scanner.addRoot(f);
            expanded.insert(expandKey(id, {}));
            owner.selectSource(Filter::Source::root, id);
        }
        refresh();
    });
}

const SourcesPanel::FolderTree& SourcesPanel::tree(juce::int64 rootId)
{
    auto& db = owner.core.db;
    if (treesAt != db.structureChangeCount())
    {
        trees.clear();
        treesAt = db.structureChangeCount();
    }
    if (const auto it = trees.find(rootId); it != trees.end())
        return it->second;
    FolderTree t;
    for (const auto& [folder, n] : db.folderCounts(rootId))
    {
        t.total[{}] += n;
        if (folder.isEmpty())
            continue;
        juce::String path;
        for (const auto& part : juce::StringArray::fromTokens(folder, "/", {}))
        {
            if (part.isEmpty())
                continue;
            t.children[path].addIfNotAlreadyThere(part);
            path = path.isEmpty() ? part : path + "/" + part;
            t.total[path] += n;
        }
    }
    for (auto& [parent, names] : t.children)
        names.sortNatural();
    return trees[rootId] = std::move(t);
}

void SourcesPanel::addFolderItems(juce::int64 rootId, const FolderTree& t, const juce::String& parent, int depth)
{
    const auto kids = t.children.find(parent);
    if (kids == t.children.end())
        return;
    for (const auto& name : kids->second)
    {
        const auto path = parent.isEmpty() ? name : parent + "/" + name;
        Item it { Item::source, name };
        it.count = t.total.count(path) != 0 ? t.total.at(path) : 0;
        it.depth = depth;
        it.src = Filter::Source::folder;
        it.id = rootId;
        it.folder = path;
        it.hasChildren = t.children.count(path) != 0;
        it.expanded = it.hasChildren && expanded.count(expandKey(rootId, path)) != 0;
        items.push_back(it);
        if (it.expanded)
            addFolderItems(rootId, t, path, depth + 1);
    }
}

void SourcesPanel::refresh()
{
    auto& db = owner.core.db;
    items.clear();
    const auto header = [this](const juce::String& text, const juce::String& icon) {
        Item h { Item::header, text };
        h.icon = icon;
        items.push_back(h);
    };
    const auto plain = [this](const juce::String& text, int count, Filter::Source src, juce::int64 id = 0) {
        Item it { Item::source, text, count };
        it.src = src;
        it.id = id;
        items.push_back(it);
        return &items.back();
    };
    header("LIBRARY", "library");
    plain("All samples", db.countAll(), Filter::Source::all);
    plain("Favourites", -1, Filter::Source::favourites);
    plain("Recently played", -1, Filter::Source::recent);
    plain("Dragged to DAW", -1, Filter::Source::dragged);
    header("FOLDERS", "folders");
    int total = 0;
    for (const auto& r : db.roots())
    {
        total += r.count;
        const auto& t = tree(r.id);
        Item root { Item::source, r.name, r.count };
        root.src = Filter::Source::root;
        root.id = r.id;
        root.offline = ! r.online;
        root.hasChildren = t.children.count({}) != 0;
        root.expanded = root.hasChildren && expanded.count(expandKey(r.id, {})) != 0;
        items.push_back(root);
        if (root.expanded)
            addFolderItems(r.id, t, {}, 1);
    }
    header("COLLECTIONS", "bookmark");
    for (const auto& c : db.collections())
        plain(c.name, c.count, Filter::Source::collection, c.id)->swatch = juce::Colour(c.colour);
    header("TOOLS", "wrench");
    plain("Duplicates", -1, Filter::Source::duplicates);
    list.updateContent();
    // The list's own selection follows the current source, so the keys move on from it.
    const int row = currentRow();
    if (row != list.getSelectedRow())
    {
        const juce::ScopedValueSetter<bool> guard(syncingSelection, true);
        if (row >= 0)
            list.selectRow(row, true, true);
        else
            list.deselectAllRows();
    }
    lastKeyboardRow = row;
    list.repaint();
    setTitle("SOURCES", {}, juce::String(total));
}

int SourcesPanel::currentRow() const
{
    for (int i = 0; i < static_cast<int>(items.size()); ++i)
        if (isCurrent(items[static_cast<std::size_t>(i)]))
            return i;
    return -1;
}

void SourcesPanel::revealCurrent()
{
    const auto& f = owner.filter;
    if (f.source != Filter::Source::root && f.source != Filter::Source::folder)
        return;
    expanded.insert(expandKey(f.sourceId, {}));
    juce::String path;
    for (const auto& part : juce::StringArray::fromTokens(f.folderPrefix, "/", {}))
    {
        if (part.isEmpty())
            continue;
        path = path.isEmpty() ? part : path + "/" + part;
        expanded.insert(expandKey(f.sourceId, path));
    }
}

void SourcesPanel::setExpanded(const Item& it, bool open)
{
    if (! it.hasChildren)
        return;
    const auto key = expandKey(it.id, it.src == Filter::Source::root ? juce::String() : it.folder);
    if (open)
        expanded.insert(key);
    else
        expanded.erase(key);
    refresh();
}

void SourcesPanel::choose(const Item& it)
{
    if (it.hasChildren)
        expanded.insert(expandKey(it.id, it.src == Filter::Source::root ? juce::String() : it.folder));
    owner.selectSource(it.src, it.id, it.folder); // refreshes the list
}

bool SourcesPanel::isCurrent(const Item& it) const
{
    const auto& f = owner.filter;
    if (it.kind != Item::source || it.src != f.source)
        return false;
    if (it.src == Filter::Source::folder)
        return it.id == f.sourceId && it.folder == f.folderPrefix;
    if (it.src == Filter::Source::root || it.src == Filter::Source::collection)
        return it.id == f.sourceId;
    return true;
}

void SourcesPanel::paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool)
{
    if (row < 0 || row >= static_cast<int>(items.size()))
        return;
    const auto& it = items[static_cast<std::size_t>(row)];
    auto r = juce::Rectangle<int>(0, 0, w, h);
    if (it.kind == Item::header)
    {
        // Headings in the accent, larger than the module captions, so the list reads as groups.
        auto line = r.withTrimmedLeft(8).withTrimmedTop(6);
        if (it.icon.isNotEmpty())
        {
            drawIcon(g, it.icon, line.removeFromLeft(14).toFloat().withSizeKeepingCentre(14, 14), theme::accent);
            line.removeFromLeft(7);
        }
        g.setFont(theme::caption(10.5f));
        g.setColour(theme::accent);
        g.drawText(it.text, line, juce::Justification::centredLeft, false);
        return;
    }
    if (isCurrent(it))
    {
        g.setColour(theme::selected);
        g.fillRoundedRectangle(r.toFloat().reduced(0, 1), 5.0f);
    }
    const bool folderRow = it.src == Filter::Source::root || it.src == Filter::Source::folder;
    if (folderRow)
    {
        // Indent per level, then the chevron (open / closed) when the folder has folders in it.
        r.removeFromLeft(8 + it.depth * 14);
        const auto chevron = r.removeFromLeft(14);
        if (it.hasChildren)
            drawIcon(g, it.expanded ? "chevronDown" : "chevronRight", chevron.toFloat().withSizeKeepingCentre(11, 11),
                     it.offline ? theme::t3 : theme::t2);
        r.removeFromLeft(3);
    }
    else
        r.removeFromLeft(8);
    r.removeFromRight(8);
    if (! it.swatch.isTransparent())
    {
        g.setColour(theme::themed(it.swatch));
        g.fillRoundedRectangle(r.removeFromLeft(8).withSizeKeepingCentre(8, 8).toFloat(), 2.0f);
        r.removeFromLeft(7);
    }
    if (it.count >= 0)
    {
        g.setFont(theme::medium(10.0f));
        g.setColour(theme::t3);
        const auto countText = it.offline ? juce::String("offline") : juce::String(it.count);
        const int countWidth = juce::jmax(28, juce::GlyphArrangement::getStringWidthInt(theme::medium(10.0f), countText) + 6);
        g.drawText(countText, r.removeFromRight(countWidth), juce::Justification::centredRight, false);
    }
    g.setFont(theme::medium(12.0f));
    g.setColour(it.offline ? theme::t3 : it.depth > 0 ? theme::t2 : theme::t1);
    g.drawText(it.text, r, juce::Justification::centredLeft, true);
}

void SourcesPanel::listBoxItemClicked(int row, const juce::MouseEvent& e)
{
    if (row < 0 || row >= static_cast<int>(items.size()))
        return;
    const auto it = items[static_cast<std::size_t>(row)];
    if (it.kind == Item::header)
    {
        refresh(); // put the list's selection back on the current source
        return;
    }
    if (e.mods.isPopupMenu())
    {
        if (it.src == Filter::Source::root)
            showRootMenu(it);
        else if (it.src == Filter::Source::collection)
            showCollectionMenu(it);
        refresh();
        return;
    }
    const bool folderRow = it.src == Filter::Source::root || it.src == Filter::Source::folder;
    if (folderRow && it.hasChildren && e.x < chevronRight(it))
    {
        setExpanded(it, ! it.expanded); // the chevron opens and closes without choosing
        return;
    }
    choose(it);
}

void SourcesPanel::selectedRowsChanged(int row)
{
    // The mouse is handled in listBoxItemClicked (a chevron click must not choose); this is the keys.
    if (syncingSelection || juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown())
        return;
    if (row < 0 || row >= static_cast<int>(items.size()))
        return;
    if (items[static_cast<std::size_t>(row)].kind == Item::header)
    {
        // Step over a heading in the direction of travel (or back, at the ends).
        const int dir = row >= lastKeyboardRow ? 1 : -1;
        int next = row + dir;
        if (next < 0 || next >= static_cast<int>(items.size()))
            next = lastKeyboardRow;
        if (next >= 0 && next != row)
            list.selectRow(next);
        return;
    }
    lastKeyboardRow = row;
    const auto it = items[static_cast<std::size_t>(row)];
    if (! isCurrent(it))
        owner.selectSource(it.src, it.id, it.folder);
}

bool SourcesPanel::keyPressed(const juce::KeyPress& k)
{
    const int row = list.getSelectedRow();
    if (row < 0 || row >= static_cast<int>(items.size()))
        return false;
    const auto it = items[static_cast<std::size_t>(row)];
    const bool folderRow = it.src == Filter::Source::root || it.src == Filter::Source::folder;
    if (! folderRow)
        return false;
    if (k == juce::KeyPress::rightKey)
    {
        if (it.hasChildren && ! it.expanded)
            setExpanded(it, true);
        else if (it.hasChildren && row + 1 < static_cast<int>(items.size()))
            list.selectRow(row + 1); // into the first folder
        return true;
    }
    if (k == juce::KeyPress::leftKey)
    {
        if (it.hasChildren && it.expanded)
            setExpanded(it, false);
        else if (it.depth > 0)
            for (int i = row - 1; i >= 0; --i) // out to the parent
                if (items[static_cast<std::size_t>(i)].depth == it.depth - 1)
                {
                    list.selectRow(i);
                    break;
                }
        return true;
    }
    return false;
}

void SourcesPanel::showRootMenu(const Item& it)
{
    juce::PopupMenu m;
    m.addItem(1, "Rescan now");
    m.addItem(2, "Show in " + link::fileManagerName());
    m.addSeparator();
    m.addItem(3, "Remove from library (files stay where they are)");
    m.showMenuAsync({}, [this, it](int r) {
        if (r == 1)
            owner.core.scanner.rescanNow();
        else if (r == 2)
        {
            if (const auto root = owner.core.db.root(it.id))
                root->folder.startAsProcess();
        }
        else if (r == 3)
        {
            owner.core.db.removeRoot(it.id);
            owner.selectSource(Filter::Source::all);
        }
        refresh();
    });
}

void SourcesPanel::showCollectionMenu(const Item& it)
{
    juce::PopupMenu m;
    m.addItem(1, "Rename...");
    m.addItem(2, "Delete collection (not its samples)");
    m.showMenuAsync({}, [this, it](int r) {
        if (r == 1)
        {
            auto* w = new juce::AlertWindow("Rename collection", {}, juce::MessageBoxIconType::NoIcon);
            w->addTextEditor("name", it.text);
            w->addButton("Rename", 1, juce::KeyPress(juce::KeyPress::returnKey));
            w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
            w->enterModalState(true, juce::ModalCallbackFunction::create([this, w, id = it.id](int res) {
                if (res == 1)
                    owner.core.db.renameCollection(id, w->getTextEditorContents("name").trim());
                refresh();
            }), true);
        }
        else if (r == 2)
        {
            owner.core.db.deleteCollection(it.id);
            owner.selectSource(Filter::Source::all);
            refresh();
        }
    });
}

void SourcesPanel::resized()
{
    auto r = content();
    auto bottom = r.removeFromBottom(theme::keyHeight);
    addFolderKey->setBounds(bottom.removeFromLeft(bottom.getWidth() / 2 - 2));
    bottom.removeFromLeft(4);
    newCollection->setBounds(bottom);
    r.removeFromBottom(6);
    list.setBounds(r.withTrimmedTop(-4));
}

// ======================================================================================================================
// Find
// ======================================================================================================================
FindPanel::FindPanel(BrowseView& o) : Module("FIND"), owner(o)
{
    search.setTextToShowWhenEmpty("Search names, folders and tags", theme::t3);
    search.setFont(theme::body(12.5f));
    search.setIndents(28, 6);
    search.onTextChange = [this] {
        owner.filter.text = search.getText();
        changed();
    };
    search.onEscapeKey = [this] { search.setText({}, true); };
    search.onReturnKey = [this] { owner.results.focusTable(); };
    addAndMakeVisible(search);

    addAndMakeVisible(type);
    type.onChange = [this](int t) {
        owner.filter.type = trayToFilterType(t);
        changed();
    };
    for (auto* e : { &bpmMin, &bpmMax })
    {
        e->setInputRestrictions(5, "0123456789.");
        e->setJustification(juce::Justification::centred);
        e->setFont(theme::semiBold(12.0f));
        e->setTextToShowWhenEmpty(e == &bpmMin ? "min" : "max", theme::t3);
        e->onTextChange = [this] {
            owner.filter.bpmMin = bpmMin.getText().getDoubleValue();
            owner.filter.bpmMax = bpmMax.getText().getDoubleValue();
            changed();
        };
        addAndMakeVisible(e);
    }
    keyButton = makeKey(*this, keys, "ANY KEY", "Only samples in this key (and its relative)");
    keyButton->getProperties().set(look::opensMenu, true);
    keyButton->onClick = [this] {
        showKeyPicker(*keyButton, owner.filter.key, true, "Any key", [this](int k) {
            if (k < -1)
                return;
            owner.filter.key = k;
            syncFromFilter();
            changed();
        });
    };
    fits = makeKey(*this, keys, "FITS SESSION", "Only samples that fit the session key: the same key or its relative (the same Camelot number). Drums always fit.");
    fits->setClickingTogglesState(true);
    fits->onClick = [this] {
        owner.filter.fitsSession = fits->getToggleState();
        changed();
    };
    for (int bars : { 1, 2, 4, 8 })
    {
        auto* b = makeKey(*this, barKeys, juce::String(bars), "Loops of " + juce::String(bars) + (bars == 1 ? " bar" : " bars"));
        b->getProperties().set(look::inTray, true);
        b->setClickingTogglesState(true);
        b->onClick = [this, b, bars] {
            if (b->getToggleState())
                owner.filter.bars.insert(bars);
            else
                owner.filter.bars.erase(bars);
            changed();
        };
    }
    energy = makeKey(*this, keys, "ANY", "Energy, 1 to 10 (from the library's own spread)");
    energy->getProperties().set(look::opensMenu, true);
    energy->onClick = [this] {
        juce::PopupMenu m;
        m.addItem(1, "Any energy", true, owner.filter.energyMin <= 1 && (owner.filter.energyMax == 0 || owner.filter.energyMax >= 10));
        m.addItem(2, "Low (1-3)");
        m.addItem(3, "Mid (4-7)");
        m.addItem(4, "High (8-10)");
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(energy), [this](int r) {
            if (r == 0)
                return;
            const int lo[] = { 0, 0, 1, 4, 8 }, hi[] = { 0, 0, 3, 7, 10 };
            owner.filter.energyMin = lo[r];
            owner.filter.energyMax = hi[r];
            syncFromFilter();
            changed();
        });
    };
    clear = makeKey(*this, keys, "CLEAR", "Clear the search and every filter");
    clear->getProperties().set(look::dim, true);
    clear->onClick = [this] {
        const auto src = owner.filter.source;
        const auto id = owner.filter.sourceId;
        const auto folder = owner.filter.folderPrefix;
        const auto sort = owner.filter.sortColumn;
        const bool asc = owner.filter.sortAscending;
        owner.filter = {};
        owner.filter.source = src;
        owner.filter.sourceId = id;
        owner.filter.folderPrefix = folder;
        owner.filter.sortColumn = sort;
        owner.filter.sortAscending = asc;
        syncFromFilter();
        changed();
    };
    save = makeKey(*this, keys, "SAVE", "Save this search as a smart collection: it fills itself as new samples match");
    save->getProperties().set(look::dim, true);
    save->onClick = [this] {
        auto* w = new juce::AlertWindow("Save as smart collection", "Samples that match this search now and later.", juce::MessageBoxIconType::NoIcon);
        w->addTextEditor("name", owner.filter.text.isNotEmpty() ? owner.filter.text : juce::String("Smart collection"));
        w->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey));
        w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        w->enterModalState(true, juce::ModalCallbackFunction::create([this, w](int r) {
            if (r != 1 || w->getTextEditorContents("name").trim().isEmpty())
                return;
            auto f = owner.filter;
            if (f.source == Filter::Source::similar)
                f.source = Filter::Source::all;
            const auto id = owner.core.db.createCollection(w->getTextEditorContents("name").trim(), theme::accent.getARGB(),
                                                           juce::JSON::toString(f.toVar(), true));
            owner.filter = {};
            owner.filter.limit = 500000;
            syncFromFilter();
            owner.selectSource(Filter::Source::collection, id);
        }), true);
    };
    tagGroup.setTooltips({ "The most used tags", "What makes the sound: kick, bass, piano, vocal, FX...",
                           "Its part in a track: tops, fill, lead, chords, full mix, song starter...",
                           "Its feel: acid, shuffle, lo-fi, tape...", "Genres, read from the files' own metadata",
                           "Everything else, your own tags among them (right-click a tag to move it to a group)" });
    tagGroup.onChange = [this](int i) {
        groupShown = i == 0 ? juce::String() : nuvo::analysis::tagGroupIds()[i - 1];
        refreshTags();
    };
    addAndMakeVisible(tagGroup);
    addAndMakeVisible(tagRow);
    refreshTags();
}

// ---- Tag menus (FIND's chips and the inspector's) ---------------------------------------------------------------------
namespace
{
enum class TagRole { filter, user, autoTag };

void filterByTag(BrowseView& owner, const juce::String& tag, bool on)
{
    if (on)
        owner.filter.tags.addIfNotAlreadyThere(tag, true);
    else
        owner.filter.tags.removeString(tag, true);
    owner.find.syncFromFilter();
    owner.filterChanged();
}

void renameTagDialog(BrowseView& owner, const juce::String& tag)
{
    auto* w = new juce::AlertWindow("Rename tag",
                                    "Renames \"" + tag + "\" on every sample and in smart collections. File and folder names that "
                                    "gave it give the new name from now on. A name already in use merges the two tags.",
                                    juce::MessageBoxIconType::NoIcon);
    w->addTextEditor("name", tag);
    w->addButton("Rename", 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    juce::Component::SafePointer<BrowseView> safe(&owner);
    w->enterModalState(true, juce::ModalCallbackFunction::create([safe, w, tag](int r) {
        const auto to = w->getTextEditorContents("name").trim();
        if (r != 1 || safe == nullptr || to.isEmpty() || to == tag)
            return;
        safe->core.renameTag(tag, to);
        auto& tags = safe->filter.tags;
        if (const int i = tags.indexOf(tag, true); i >= 0)
        {
            tags.remove(i);
            tags.addIfNotAlreadyThere(to, true);
        }
        safe->find.syncFromFilter();
        safe->detailChanged();
    }), true);
}

void deleteTagDialog(BrowseView& owner, const juce::String& tag)
{
    const int count = owner.core.db.tagUseCount(tag);
    auto* w = new juce::AlertWindow("Delete tag",
                                    "Takes \"" + tag + "\" off " + juce::String(count) + (count == 1 ? " sample" : " samples")
                                        + " and out of smart collections. File and folder names stop giving it (the tag "
                                          "dictionary lists it under renames, to undo). The files are not touched.",
                                    juce::MessageBoxIconType::NoIcon);
    w->addButton("Delete", 1);
    w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    juce::Component::SafePointer<BrowseView> safe(&owner);
    w->enterModalState(true, juce::ModalCallbackFunction::create([safe, tag](int r) {
        if (r != 1 || safe == nullptr)
            return;
        safe->core.deleteTag(tag);
        safe->filter.tags.removeString(tag, true);
        safe->find.syncFromFilter();
        safe->detailChanged();
    }), true);
}

void showTagMenu(BrowseView& owner, juce::Component* target, const juce::String& tag, TagRole role, juce::int64 sampleId)
{
    const bool filtering = owner.filter.tags.contains(tag, true);
    juce::PopupMenu m;
    m.addSectionHeader(tag);
    m.addItem(1, filtering ? "Stop filtering by this tag" : "Only samples tagged " + tag);
    if (role == TagRole::user)
        m.addItem(2, "Remove from this sample");
    if (role == TagRole::autoTag)
        m.addItem(3, "Hide on this sample");
    juce::PopupMenu groups;
    const auto current = owner.core.db.tagGroup(tag);
    const auto& ids = nuvo::analysis::tagGroupIds();
    for (int i = 0; i < ids.size(); ++i)
        groups.addItem(20 + i, ids[i].substring(0, 1).toUpperCase() + ids[i].substring(1), true, ids[i] == current);
    m.addSubMenu("Group", groups);
    m.addSeparator();
    m.addItem(4, "Rename tag...");
    m.addItem(5, "Delete tag from library...");
    juce::Component::SafePointer<BrowseView> safe(&owner);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(target), [safe, tag, filtering, sampleId](int r) {
        if (safe == nullptr)
            return;
        auto& o = *safe;
        if (r == 1)
            filterByTag(o, tag, ! filtering);
        else if (r == 2)
        {
            o.core.db.removeTag(sampleId, tag);
            o.detailChanged();
        }
        else if (r == 3)
        {
            o.core.db.hideTag(sampleId, tag);
            o.detailChanged();
        }
        else if (r == 4)
            renameTagDialog(o, tag);
        else if (r == 5)
            deleteTagDialog(o, tag);
        else if (r >= 20 && r < 20 + nuvo::analysis::tagGroupIds().size())
        {
            o.core.setTagGroup(tag, nuvo::analysis::tagGroupIds()[r - 20]);
            o.find.refreshTags();
        }
    });
}
} // namespace

void FindPanel::changed() { owner.filterChanged(); }

void FindPanel::syncFromFilter()
{
    const auto& f = owner.filter;
    if (search.getText() != f.text)
        search.setText(f.text, false);
    type.setSelected(trayToFilterType(f.type)); // the mapping is its own inverse
    bpmMin.setText(f.bpmMin > 0 ? bpmText(f.bpmMin) : juce::String(), false);
    bpmMax.setText(f.bpmMax > 0 ? bpmText(f.bpmMax) : juce::String(), false);
    keyButton->setButtonText(f.key >= 0 ? rk::camelotCode(f.key) + " " + rk::keyShortName(f.key) : juce::String("ANY KEY"));
    keyButton->setToggleState(f.key >= 0, juce::dontSendNotification);
    fits->setToggleState(f.fitsSession, juce::dontSendNotification);
    const int barsList[] = { 1, 2, 4, 8 };
    for (int i = 0; i < barKeys.size(); ++i)
        barKeys[i]->setToggleState(f.bars.count(barsList[i]) != 0, juce::dontSendNotification);
    const bool anyEnergy = f.energyMin <= 1 && (f.energyMax == 0 || f.energyMax >= 10);
    energy->setButtonText(anyEnergy ? juce::String("ANY") : juce::String(juce::jmax(1, f.energyMin)) + "-" + juce::String(f.energyMax));
    energy->setToggleState(! anyEnergy, juce::dontSendNotification);
    for (auto* chip : tagChips)
        chip->setToggleState(f.tags.contains(chip->getButtonText()), juce::dontSendNotification);
}

void FindPanel::refreshTags()
{
    auto tags = owner.core.db.allTags(groupShown.isEmpty() ? 14 : 24, groupShown);
    juce::StringArray current;
    for (auto* c : tagChips)
        current.add(c->getButtonText());
    for (const auto& t : owner.filter.tags)
        tags.addIfNotAlreadyThere(t);
    if (tags == current)
        return;
    tagChips.clear();
    for (const auto& t : tags)
    {
        auto* chip = makeMenuKey(tagRow, tagChips, t, "Only samples tagged " + t + ". Right-click to rename or delete the tag.");
        chip->onMenu = [this, chip] { showTagMenu(owner, chip, chip->getButtonText(), TagRole::filter, 0); };
        chip->getProperties().set(look::chip, true);
        chip->setClickingTogglesState(true);
        chip->setToggleState(owner.filter.tags.contains(t), juce::dontSendNotification);
        chip->onClick = [this, chip] {
            if (chip->getToggleState())
                owner.filter.tags.addIfNotAlreadyThere(chip->getButtonText());
            else
                owner.filter.tags.removeString(chip->getButtonText());
            changed();
        };
    }
    resized();
}

void FindPanel::paint(juce::Graphics& g)
{
    Module::paint(g);
    for (const auto& c : caps)
    {
        g.setFont(theme::caption(8.5f));
        g.setColour(theme::t2);
        g.drawText(c.text, c.r, juce::Justification::centredLeft, false);
    }
    if (owner.filter.fitsSession)
        if (const auto st = owner.core.session.state(); st.key < 0)
        {
            g.setFont(theme::medium(10.0f));
            g.setColour(theme::cue);
            g.drawText("no session key yet", fits->getBounds().translated(0, theme::keyHeight).withHeight(10), juce::Justification::centred, false);
        }
}

void FindPanel::paintOverChildren(juce::Graphics& g)
{
    drawIcon(g, "search", search.getBounds().removeFromLeft(28).toFloat().withSizeKeepingCentre(14, 14), theme::t3);
}

void FindPanel::resized()
{
    caps.clear();
    auto r = content();
    search.setBounds(r.removeFromTop(28));
    r.removeFromTop(6);
    auto line = r.removeFromTop(theme::keyHeight);
    const auto cap = [&](const juce::String& text) {
        const int w = juce::GlyphArrangement::getStringWidthInt(theme::caption(8.5f), text) + 4;
        caps.push_back({ line.removeFromLeft(w), text });
        line.removeFromLeft(4);
    };
    cap("TYPE");
    type.setBounds(line.removeFromLeft(type.idealWidth() + 4));
    line.removeFromLeft(12);
    cap("BPM");
    bpmMin.setBounds(line.removeFromLeft(44));
    caps.push_back({ line.removeFromLeft(10), "-" });
    bpmMax.setBounds(line.removeFromLeft(44));
    line.removeFromLeft(12);
    cap("KEY");
    keyButton->setBounds(line.removeFromLeft(96));
    line.removeFromLeft(4);
    fits->setBounds(line.removeFromLeft(100));
    line.removeFromLeft(12);
    cap("BARS");
    for (auto* b : barKeys)
    {
        b->setBounds(line.removeFromLeft(26));
        line.removeFromLeft(2);
    }
    line.removeFromLeft(10);
    cap("ENERGY");
    energy->setBounds(line.removeFromLeft(54));
    r.removeFromTop(6);
    auto tags = r.removeFromTop(22);
    clear->setBounds(tags.removeFromRight(56));
    tags.removeFromRight(4);
    save->setBounds(tags.removeFromRight(50));
    tags.removeFromRight(8);
    tagGroup.setBounds(tags.removeFromLeft(tagGroup.idealWidth() + 4).withSizeKeepingCentre(tagGroup.idealWidth() + 4, theme::keyHeight + 2));
    tags.removeFromLeft(8);
    tagRow.setBounds(tags);
    int x = 0;
    for (auto* chip : tagChips)
    {
        const int w = juce::GlyphArrangement::getStringWidthInt(theme::semiBold(10.0f), chip->getButtonText()) + 20;
        chip->setVisible(x + w <= tagRow.getWidth());
        chip->setBounds(x, 0, w, 22);
        x += w + 5;
    }
}

// ======================================================================================================================
// Results
// ======================================================================================================================
ResultsPanel::ResultsPanel(BrowseView& o) : Module("RESULTS"), owner(o)
{
    table.setModel(this);
    table.setRowHeight(27);
    table.setHeaderHeight(24);
    table.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    table.setMultipleSelectionEnabled(false);
    auto& h = table.getHeader();
    using F = juce::TableHeaderComponent::ColumnPropertyFlags;
    const int fixed = F::visible | F::notResizable | F::notSortable;
    h.addColumn({}, colPlay, 26, 26, 26, fixed);
    h.addColumn({}, colWave, 96, 96, 96, fixed);
    h.addColumn("NAME", colName, 260, 120, 2000, F::defaultFlags);
    h.addColumn("TYPE", colType, 104, 60, 140, F::defaultFlags);
    h.addColumn("BPM", colBpm, 56, 48, 80, F::defaultFlags);
    h.addColumn("KEY", colKey, 112, 80, 160, F::defaultFlags);
    h.addColumn("BARS / ROOT", colBars, 76, 60, 110, F::defaultFlags);
    h.addColumn("TAGS", colTags, 150, 60, 600, F::visible | F::resizable);
    h.addColumn("ENERGY", colEnergy, 54, 44, 80, F::defaultFlags);
    h.addColumn("RATING", colRating, 70, 70, 80, F::defaultFlags);
    h.setStretchToFitActive(true);
    h.setSortColumnId(colName, true);
    table.setOutlineThickness(0);
    addAndMakeVisible(table);
    setWantsKeyboardFocus(false);
}

void ResultsPanel::setIds(std::vector<juce::int64> newIds)
{
    const auto keep = table.getSelectedRow() >= 0 && table.getSelectedRow() < count() ? ids[static_cast<std::size_t>(table.getSelectedRow())] : juce::int64 { -1 };
    ids = std::move(newIds);
    cache.clear();
    suppressAudition = true;
    table.updateContent();
    if (keep >= 0)
        selectId(keep);
    suppressAudition = false;
    table.repaint();
}

const SampleRow* ResultsPanel::rowAt(int row) const
{
    if (row < 0 || row >= count())
        return nullptr;
    const auto id = ids[static_cast<std::size_t>(row)];
    if (auto it = cache.find(id); it != cache.end())
        return &it->second;
    // Load the page around it in one go, and have the scanner analyse what is on screen first.
    constexpr int page = 64;
    if (cache.size() > 4096)
        cache.clear();
    const int from = row / page * page, to = std::min(count(), from + page);
    std::vector<juce::int64> want;
    for (int i = from; i < to; ++i)
        if (! cache.contains(ids[static_cast<std::size_t>(i)]))
            want.push_back(ids[static_cast<std::size_t>(i)]);
    std::vector<juce::int64> pending;
    for (auto& r : owner.core.db.rows(want))
    {
        if (r.status == SampleStatus::pending)
            pending.push_back(r.id);
        cache.emplace(r.id, std::move(r));
    }
    if (! pending.empty())
        owner.core.scanner.prioritise(pending);
    const auto it = cache.find(id);
    return it != cache.end() ? &it->second : nullptr;
}

void ResultsPanel::selectId(juce::int64 id)
{
    for (int i = 0; i < count(); ++i)
        if (ids[static_cast<std::size_t>(i)] == id)
        {
            table.selectRow(i, false, true);
            return;
        }
    table.deselectAllRows();
}

std::optional<SampleRow> ResultsPanel::selectedRow() const
{
    if (const auto* r = rowAt(table.getSelectedRow()))
        return *r;
    return {};
}

void ResultsPanel::setStatus(const juce::String& l, const juce::String& r, float p)
{
    if (l == statusLeft && r == statusRight && std::abs(p - statusProgress) < 0.002f)
        return;
    statusLeft = l;
    statusRight = r;
    statusProgress = p;
    repaint(0, getHeight() - 30, getWidth(), 30);
}

void ResultsPanel::paint(juce::Graphics& g)
{
    Module::paint(g);
    auto c = content();
    theme::paintWell(g, c.toFloat());
    auto status = c.removeFromBottom(24);
    g.setColour(theme::divider);
    g.drawHorizontalLine(status.getY(), static_cast<float>(status.getX()), static_cast<float>(status.getRight()));
    status = status.reduced(10, 0);
    g.setFont(theme::medium(10.0f));
    g.setColour(theme::t3);
    if (statusProgress >= 0.0f)
    {
        auto bar = status.removeFromRight(70).withSizeKeepingCentre(70, 4).toFloat();
        g.setColour(juce::Colour(0xff222222));
        g.fillRoundedRectangle(bar, 2.0f);
        g.setColour(theme::accent);
        g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * statusProgress), 2.0f);
        status.removeFromRight(8);
        g.setColour(theme::t3);
    }
    g.drawText(statusRight, status, juce::Justification::centredRight, true);
    g.drawText(statusLeft, status, juce::Justification::centredLeft, true);
    if (ids.empty())
    {
        g.setFont(theme::medium(12.0f));
        const bool empty = owner.core.db.roots().empty();
        g.drawText(empty ? "Add a folder of samples to begin: SOURCES, + FOLDER" : "Nothing matches. Loosen a filter, or CLEAR.",
                   c.withTrimmedTop(24), juce::Justification::centred, true);
    }
}

void ResultsPanel::resized()
{
    auto c = content();
    c.removeFromBottom(24);
    table.setBounds(c.reduced(0, 1));
}

void ResultsPanel::paintRowBackground(juce::Graphics& g, int row, int w, int h, bool selected)
{
    if (selected)
        g.fillAll(theme::selected);
    else if (row % 2 == 1)
        g.fillAll(theme::rowAlt);
    (void) w;
    (void) h;
}

void ResultsPanel::paintCell(juce::Graphics& g, int row, int column, int w, int h, bool selected)
{
    // The selected row's text is yellow, whatever shade it would otherwise be.
    const auto ink = [selected](juce::Colour c) { return selected ? theme::selectedText : c; };
    const auto* found = rowAt(row);
    if (found == nullptr)
        return;
    const auto& r = *found;
    const auto area = juce::Rectangle<int>(0, 0, w, h).reduced(4, 0);
    const bool pending = r.status == SampleStatus::pending;
    const bool isPreview = r.id == owner.core.previewId();
    const bool playing = isPreview && owner.core.engine.isPlaying(0);
    g.setFont(theme::medium(11.5f));
    switch (column)
    {
        case colPlay:
            drawIcon(g, playing ? "stop" : "play", area.toFloat().withSizeKeepingCentre(12, 12), playing ? theme::play : theme::t3);
            break;
        case colWave:
        {
            if (pending || r.status == SampleStatus::error)
                break;
            const auto wv = owner.core.db.wave(r.id);
            const auto& ov = wv.overview;
            const auto b = area.toFloat().reduced(0, 5);
            const int n = 64;
            const auto plain = isPreview ? theme::waveMono : theme::t3.brighter(0.2f);
            for (int i = 0; i < n; ++i)
            {
                int peak = 0;
                for (int k = i * 4; k < i * 4 + 4; ++k)
                    peak = std::max<int>(peak, ov[static_cast<std::size_t>(k)]);
                const float v = std::max(0.5f, peak / 255.0f * b.getHeight() * 0.5f);
                // Each bar in the colour of its sound; dimmer than the one playing, so the preview stands out.
                const auto c = toneAt(ov, wv.tone, i * 4 - 2, i * 4 + 6);
                g.setColour(c ? (isPreview ? *c : c->withMultipliedSaturation(theme::live().rowWaveSaturation).withMultipliedBrightness(theme::live().rowWaveBrightness)) : plain);
                g.fillRect(juce::Rectangle<float>(b.getX() + b.getWidth() * i / n, b.getCentreY() - v, b.getWidth() / n * 0.7f, 2 * v));
            }
            if (isPreview)
            {
                const float x = b.getX() + b.getWidth() * owner.core.engine.position(0);
                g.setColour(theme::play);
                g.fillRect(juce::Rectangle<float>(x - 0.5f, b.getY() - 2, 1.5f, b.getHeight() + 4));
            }
            break;
        }
        case colName:
        {
            g.setColour(ink(r.online ? theme::t1 : theme::t3));
            const auto name = r.name.upToLastOccurrenceOf(".", false, false);
            const int nw = juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), name);
            g.drawText(name, area, juce::Justification::centredLeft, true);
            if (r.folder.isNotEmpty() && nw + 12 < area.getWidth())
            {
                g.setFont(theme::body(10.5f));
                g.setColour(ink(theme::t3));
                g.drawText(r.folder, area.withTrimmedLeft(nw + 6), juce::Justification::centredLeft, true);
            }
            break;
        }
        case colType:
        {
            g.setFont(theme::medium(10.5f));
            g.setColour(ink(theme::t2));
            juce::String t = typeText(r);
            if (! pending && r.kind > 0 && r.kind < 5)
                t << juce::String(juce::CharPointer_UTF8(" \xc2\xb7"" ")) << kindNames[r.kind];
            if (r.status == SampleStatus::error)
                t = "can't read";
            g.drawText(t, area, juce::Justification::centredLeft, true);
            break;
        }
        case colBpm:
        {
            g.setColour(ink(pending ? theme::t3 : theme::t1));
            auto text = pending ? juce::String("...") : r.type == 2 ? bpmText(r.bpm) : juce::String("-");
            auto a = area;
            if (r.bpmDisagrees && ! pending)
            {
                g.setColour(theme::cue);
                g.setFont(theme::bold(11.0f));
                g.drawText("!", a.removeFromLeft(8), juce::Justification::centredLeft, false);
                g.setFont(theme::medium(11.5f));
                g.setColour(ink(theme::t1));
            }
            g.drawText(text, a, juce::Justification::centredRight, false);
            break;
        }
        case colKey:
        {
            if (pending)
            {
                g.setColour(ink(theme::t3));
                g.drawText("...", area, juce::Justification::centredLeft, false);
                break;
            }
            auto a = area;
            if (r.camelot.isNotEmpty())
            {
                theme::paintCamelot(g, a.removeFromLeft(30).withSizeKeepingCentre(30, 17).toFloat(), r.camelot, owner.fitsSession(r));
                a.removeFromLeft(6);
                g.setColour(ink(theme::t1));
                g.drawText(rk::keyShortName(r.key), a, juce::Justification::centredLeft, true);
            }
            else if (r.chord >= 0)
            {
                g.setColour(ink(theme::t2));
                g.drawText(rk::chordName(r.chord), a, juce::Justification::centredLeft, true);
            }
            else
            {
                g.setColour(ink(theme::t3));
                g.drawText(r.kind == 1 ? "drums" : "-", a, juce::Justification::centredLeft, true);
            }
            if (r.keyDisagrees)
            {
                g.setColour(theme::cue);
                g.setFont(theme::bold(11.0f));
                g.drawText("!", area, juce::Justification::centredRight, false);
            }
            break;
        }
        case colBars:
        {
            g.setColour(ink(theme::t1));
            juce::String t = "-";
            if (! pending)
            {
                if (r.type == 2 && r.bars > 0.0)
                    t = juce::String(r.bars, r.bars == std::floor(r.bars) ? 0 : 1) + (r.bars == 1.0 ? " bar" : " bars");
                else if (r.rootMidi >= 0.0)
                {
                    t = noteText(r.rootMidi);
                    const auto pcOf = [](double m) { return ((static_cast<int>(std::lround(m)) % 12) + 12) % 12; };
                    if (r.lowerMidi >= 0.0 && pcOf(r.lowerMidi) != pcOf(r.rootMidi)) // two notes, the root on top: "D3/A"
                        t += "/" + rk::noteName(pcOf(r.lowerMidi));
                    if (r.kind == 1 && std::abs(r.rootMidi - std::round(r.rootMidi)) >= 0.1) // a drum's tuning: "F#1 -40 ct"
                        t += " " + nuvo::analysis::centsText(r.rootMidi);
                    if (r.rootConfidence < 0.6) // a root to go by, not a sure one
                    {
                        t = "~" + t;
                        g.setColour(ink(theme::t3));
                    }
                }
                else
                    t = juce::String(r.duration, 2) + " s";
            }
            g.drawText(t, area, juce::Justification::centredRight, false);
            break;
        }
        case colTags:
            g.setFont(theme::medium(10.5f));
            g.setColour(ink(theme::t2));
            g.drawText(r.tags, area, juce::Justification::centredLeft, true);
            break;
        case colEnergy:
        {
            if (pending || r.energyRaw <= 0.0)
                break;
            const int level = owner.core.db.energyLevel(r.energyRaw);
            auto b = area.withSizeKeepingCentre(area.getWidth(), 4).toFloat();
            g.setColour(juce::Colour(0xff222222));
            g.fillRoundedRectangle(b, 2.0f);
            g.setColour(ink(theme::t2));
            g.fillRoundedRectangle(b.withWidth(b.getWidth() * level / 10.0f), 2.0f);
            break;
        }
        case colRating:
            stars(g, area.toFloat().withSizeKeepingCentre(64, 11), r.rating, ink(theme::t1), theme::t3.withAlpha(0.5f));
            if (r.favourite)
                drawIcon(g, "heartOn", area.toFloat().removeFromRight(4).withX(static_cast<float>(area.getRight()) - 2.0f).withSizeKeepingCentre(9, 9),
                         theme::slotB);
            break;
        default: break;
    }
}

void ResultsPanel::cellClicked(int row, int column, const juce::MouseEvent& e)
{
    const auto* found = rowAt(row);
    if (found == nullptr)
        return;
    const auto clicked = *found;
    if (e.mods.isPopupMenu())
    {
        table.selectRow(row);
        showRowMenu(row);
        return;
    }
    if (column == colPlay)
        owner.core.togglePreview(clicked);
    else if (column == colRating)
    {
        const auto& r = clicked;
        const auto cell = table.getCellPosition(colRating, row, true);
        const int star = juce::jlimit(0, 5, (e.getEventRelativeTo(&table).x - cell.getX() - (cell.getWidth() - 64) / 2) / 13 + 1);
        owner.core.db.setRating(r.id, star == r.rating ? 0 : star);
        owner.detailChanged();
    }
}

void ResultsPanel::cellDoubleClicked(int row, int, const juce::MouseEvent&)
{
    if (const auto* r = rowAt(row))
        owner.core.preview(SampleRow(*r));
}

void ResultsPanel::returnKeyPressed(int row)
{
    if (const auto* r = rowAt(row))
        owner.core.preview(SampleRow(*r));
}

void ResultsPanel::selectedRowsChanged(int)
{
    owner.selectionChanged(selectedRow(), ! suppressAudition);
}

void ResultsPanel::sortOrderChanged(int column, bool forwards)
{
    const char* names[] = { "", "", "", "name", "type", "bpm", "key", "bars", "tags", "energy", "rating" };
    owner.filter.sortColumn = column >= 0 && column <= colRating ? names[column] : "name";
    if (owner.filter.sortColumn == "tags")
        owner.filter.sortColumn = "folder";
    owner.filter.sortAscending = forwards;
    owner.filterChanged();
}

bool ResultsPanel::keyPressed(const juce::KeyPress& k)
{
    const auto sel = selectedRow();
    if (k == juce::KeyPress::spaceKey)
    {
        if (sel)
            owner.core.togglePreview(*sel);
        else if (owner.core.engine.isPlaying(0))
            owner.core.stopPreview();
        return true;
    }
    if (sel && (k.getTextCharacter() == 'f' || k.getTextCharacter() == 'F'))
    {
        owner.core.db.setFavourite(sel->id, ! sel->favourite);
        owner.detailChanged();
        return true;
    }
    if (sel && k.getTextCharacter() >= '0' && k.getTextCharacter() <= '5')
    {
        owner.core.db.setRating(sel->id, k.getTextCharacter() - '0');
        owner.detailChanged();
        return true;
    }
    return false;
}

juce::var ResultsPanel::getDragSourceDescription(const juce::SparseSet<int>& rows)
{
    // A row dragged out of the window: the file as it is on disk. (The preview's DRAG handle gives the processed one.)
    if (rows.isEmpty())
        return {};
    const int row = rows[0];
    const auto* r = rowAt(row);
    if (r == nullptr || ! r->file.existsAsFile())
        return {};
    const auto file = r->file;
    owner.core.db.noteDragged(r->id);
    juce::MessageManager::callAsync([file] {
        juce::DragAndDropContainer::performExternalDragDropOfFiles({ file.getFullPathName() }, false);
    });
    return {};
}

void ResultsPanel::showRowMenu(int row)
{
    const auto* found = rowAt(row);
    if (found == nullptr)
        return;
    const auto r = *found;
    juce::PopupMenu m, layers, collections;
    m.addItem(1, "Play");
    for (int i = 0; i < 4; ++i)
        layers.addItem(10 + i, "Layer " + juce::String::charToString(static_cast<juce::juce_wchar>('A' + i)));
    m.addSubMenu("Send to layer", layers);
    const auto cols = plainCollections(owner.core.db);
    for (std::size_t i = 0; i < cols.size(); ++i)
        collections.addItem(100 + static_cast<int>(i), cols[i].name);
    m.addSubMenu("Add to collection", collections, ! cols.empty());
    m.addItem(2, "Find similar sounds");
    m.addSeparator();
    m.addItem(3, r.favourite ? "Remove from favourites" : "Favourite");
    m.addItem(4, "Show in " + link::fileManagerName());
    m.addItem(5, "Analyse again");
    m.showMenuAsync({}, [this, r, cols](int res) {
        if (res == 1)
            owner.core.preview(r);
        else if (res >= 10 && res < 14)
            owner.core.toLayer(res - 10, r);
        else if (res >= 100)
            owner.core.db.addToCollection(cols[static_cast<std::size_t>(res - 100)].id, r.id);
        else if (res == 2)
            owner.selectSource(Filter::Source::similar, r.id);
        else if (res == 3)
            owner.core.db.setFavourite(r.id, ! r.favourite);
        else if (res == 4)
            r.file.revealToUser();
        else if (res == 5)
        {
            owner.core.db.requestReanalysis(r.id);
            owner.core.scanner.rescanNow();
        }
        owner.detailChanged();
    });
}

// ======================================================================================================================
// Preview
// ======================================================================================================================
void DragHandle::paint(juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    const bool on = isEnabled();
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xff3a3a3a), 0, 0, juce::Colour(0xff2e2e2e), 0, r.getHeight(), false));
    g.fillRoundedRectangle(r, theme::keyRadius);
    g.setColour(juce::Colour(0x14ffffff));
    g.drawHorizontalLine(0, theme::keyRadius, r.getWidth() - theme::keyRadius);
    const auto c = on ? theme::t1 : theme::t3;
    drawIcon(g, "drag", r.withHeight(r.getHeight() - 14).withSizeKeepingCentre(20, 20).translated(0, 0), c);
    g.setColour(c);
    g.setFont(theme::font(theme::boldFace(), 9.0f, 0.08f));
    g.drawText(label, r.removeFromBottom(r.getHeight() * 0.5f - 6).translated(0, -2), juce::Justification::centred, false);
}

void DragHandle::mouseDrag(const juce::MouseEvent& e)
{
    if (dragging || e.getDistanceFromDragStart() < 6 || ! render || ! isEnabled())
        return;
    dragging = true;
    setMouseCursor(juce::MouseCursor::WaitCursor);
    const auto files = render();
    setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    if (! files.isEmpty())
        juce::DragAndDropContainer::performExternalDragDropOfFiles(files, false, this, [this] { dragging = false; });
    else
        dragging = false;
}

PreviewPanel::PreviewPanel(BrowseView& o) : Module("PREVIEW"), owner(o)
{
    addAndMakeVisible(wave);
    wave.setEmptyText("Select a sample to hear it. Arrow keys move and play; space stops.");
    playKey = makeKey(*this, keys, {}, "Play / stop (space)", "play");
    playKey->onClick = [this] {
        if (shown)
            owner.core.togglePreview(*shown);
    };
    reverse = makeKey(*this, keys, "REV", "Play backwards", "reverse");
    loop = makeKey(*this, keys, "LOOP", "Loop, or play once", "loop");
    for (auto* b : { reverse, loop })
    {
        b->setClickingTogglesState(true);
        b->onClick = [this] { pushSettings(); };
    }
    loop->setToggleState(true, juce::dontSendNotification);
    for (int i = 0; i < 4; ++i)
    {
        const auto name = juce::String::charToString(static_cast<juce::juce_wchar>('A' + i));
        auto* b = makeKey(*this, keys, name, "Send to layer " + name + " (EDIT)");
        b->getProperties().set(look::litColour, static_cast<juce::int64>(theme::layerColour(i).getARGB()));
        b->onClick = [this, i] {
            if (shown)
                owner.core.toLayer(i, *shown);
        };
        toLayer[static_cast<std::size_t>(i)] = b;
    }
    for (auto* w : { &tempoLine, &keyLine, &transpose })
        addAndMakeVisible(w);
    tempoLine.setTooltip("The sample's tempo, and the tempo it plays at");
    keyLine.setTooltip("The sample's key, and the shift that fits it to the session key");
    transpose.setTooltip("Your own shift, on top of the key match, in semitones");
    transpose.onStep = [this](int d) {
        userTranspose = juce::jlimit(-24, 24, userTranspose + juce::jlimit(-1, 1, d) * (std::abs(d) >= 10 ? 12 : 1));
        pushSettings();
    };
    level.setSliderStyle(juce::Slider::LinearHorizontal);
    level.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    level.setRange(-24.0, 6.0, 0.1);
    level.setValue(0.0, juce::dontSendNotification);
    level.setDoubleClickReturnValue(true, 0.0);
    level.setColour(juce::Slider::trackColourId, theme::t2);
    level.setTooltip("Preview level");
    level.onValueChange = [this] { pushSettings(); };
    addAndMakeVisible(level);
    addAndMakeVisible(drag);
    drag.setTooltip("Drag into your DAW: the sample as you hear it (tempo, key, reverse), as a WAV");
    drag.setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    drag.render = [this]() -> juce::StringArray {
        if (! shown)
            return {};
        if (owner.core.previewId() != shown->id || owner.core.engine.source(0) == nullptr
            || owner.core.engine.source(0)->sampleId != shown->id)
        {
            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            auto src = loadSource(fm, *shown, owner.core.session.settings().startAtFirstSound);
            if (src == nullptr)
                return {};
            owner.core.engine.load(0, src, false);
        }
        const auto f = owner.core.renderPreviewForDrag();
        return f.existsAsFile() ? juce::StringArray { f.getFullPathName() } : juce::StringArray {};
    };
    showSample({});
    startTimerHz(30);
}

void PreviewPanel::pushSettings()
{
    auto s = owner.core.engine.settings(0);
    s.reverse = reverse->getToggleState();
    s.loop = loop->getToggleState();
    s.transpose = userTranspose;
    s.gain = juce::Decibels::decibelsToGain(static_cast<float>(level.getValue()));
    owner.core.engine.setSettings(0, s);
    wave.setReversed(s.reverse);
    timerCallback();
}

void PreviewPanel::showSample(const std::optional<SampleRow>& row)
{
    shown = row;
    const bool any = row.has_value();
    for (auto* k : keys)
        k->setEnabled(any);
    drag.setEnabled(any && row->online);
    if (! any)
    {
        wave.setWave({}, false);
        setTitle("PREVIEW");
        return;
    }
    wave.setWave(owner.core.db.wave(row->id), row->status == SampleStatus::ok);
    wave.setEmptyText(row->status == SampleStatus::pending ? "Analysing..." : row->status == SampleStatus::error ? "Can't read this file" : "");
    const double beats = row->type == 2 && row->bars > 0 ? row->bars * 4.0 : 0.0;
    wave.setGrid(beats, 4);
    std::vector<double> on;
    if (const auto d = owner.core.db.detail(row->id); d && d->row.duration > 0.0)
        for (double t : d->onsets)
            on.push_back(t / d->row.duration);
    wave.setOnsets(std::move(on));
    setTitle("PREVIEW", row->name.upToLastOccurrenceOf(".", false, false), row->folder);
    timerCallback();
}

void PreviewPanel::timerCallback()
{
    if (! shown)
        return;
    const bool isThis = owner.core.previewId() == shown->id;
    const bool playing = isThis && owner.core.engine.isPlaying(0);
    wave.setPlayhead(isThis ? owner.core.engine.position(0) : -1.0f, playing);
    playKey->getProperties().set(look::icon, playing ? "stop" : "play");
    playKey->setToggleState(playing, juce::dontSendNotification);
    playKey->getProperties().set(look::litColour, static_cast<juce::int64>(theme::play.getARGB()));

    const auto st = owner.core.session.state();
    const auto t = owner.core.engine.target();
    if (shown->type == 2 && shown->bpm > 0.0)
    {
        const bool stretched = t.syncTempo && std::abs(shown->bpm - st.bpm) > 0.01;
        tempoLine.setText(bpmText(shown->bpm) + (stretched ? "  >  " + bpmText(st.bpm) : juce::String()), stretched ? theme::accent : theme::t1);
        tempoLine.setSmall("BPM");
    }
    else
    {
        tempoLine.setText(shown->type == 1 ? "ONE-SHOT" : "-", theme::t2);
        tempoLine.setSmall({});
    }
    SourceAudio probe;
    probe.key = shown->key;
    probe.camelot = shown->camelot;
    probe.kind = shown->kind;
    probe.rootMidi = shown->rootMidi;
    probe.chord = shown->chord;
    const int shift = t.followKey ? PlaybackEngine::keyShiftFor(probe, st.key) : 0;
    juce::String k = shown->camelot.isNotEmpty() ? shown->camelot + " " + rk::keyShortName(shown->key)
                     : shown->rootMidi >= 0.0  ? noteText(shown->rootMidi)
                                               : juce::String("no key");
    if (st.key >= 0 && shift != 0)
        keyLine.setText(k + "  >  " + rk::camelotCode(st.key) + " " + rk::keyShortName(st.key) + "  " + (shift > 0 ? "+" : "")
                            + juce::String(shift), theme::accent);
    else
        keyLine.setText(k + (st.key >= 0 && (shown->key >= 0 || shown->rootMidi >= 0) ? "  fits" : ""), shown->key >= 0 ? theme::t1 : theme::t2);
    transpose.setText((userTranspose > 0 ? "+" : "") + juce::String(userTranspose), userTranspose != 0 ? theme::accent : theme::t1);
    transpose.setSmall("ST");
    for (int i = 0; i < 4; ++i)
        toLayer[static_cast<std::size_t>(i)]->setToggleState(owner.core.layer(i).id == shown->id && shown->id != 0, juce::dontSendNotification);
    owner.results.repaintPlaying();
}

void PreviewPanel::paint(juce::Graphics& g)
{
    Module::paint(g);
    auto c = content();
    c.removeFromTop(c.getHeight() - theme::keyHeight - 13);
    const auto capRow = c.removeFromTop(11);
    const auto capAt = [&](juce::Component& comp, const juce::String& text) {
        paintCaption(g, comp.getBounds().withY(capRow.getY()).withHeight(10), text);
    };
    capAt(tempoLine, "TEMPO");
    capAt(keyLine, "KEY");
    capAt(transpose, "TRANSPOSE");
    capAt(level, "LEVEL");
    capAt(*toLayer[0], "TO LAYER");
}

void PreviewPanel::resized()
{
    auto c = content();
    auto controls = c.removeFromBottom(theme::keyHeight);
    c.removeFromBottom(15);
    drag.setBounds(c.removeFromRight(62));
    c.removeFromRight(6);
    wave.setBounds(c);
    playKey->setBounds(controls.removeFromLeft(34));
    controls.removeFromLeft(6);
    tempoLine.setBounds(controls.removeFromLeft(140));
    controls.removeFromLeft(6);
    keyLine.setBounds(controls.removeFromLeft(160));
    controls.removeFromLeft(6);
    transpose.setBounds(controls.removeFromLeft(118));
    controls.removeFromLeft(6);
    reverse->setBounds(controls.removeFromLeft(62));
    controls.removeFromLeft(4);
    loop->setBounds(controls.removeFromLeft(64));
    controls.removeFromLeft(10);
    for (int i = 3; i >= 0; --i)
    {
        toLayer[static_cast<std::size_t>(i)]->setBounds(controls.removeFromRight(28));
        controls.removeFromRight(3);
    }
    controls.removeFromRight(10);
    level.setBounds(controls.withTrimmedLeft(4));
}

// ======================================================================================================================
// Inspector
// ======================================================================================================================
InspectorPanel::InspectorPanel(BrowseView& o) : Module("INSPECTOR"), owner(o)
{
    tagEntry.setTextToShowWhenEmpty("Add a tag", theme::t3);
    tagEntry.setFont(theme::body(12.0f));
    tagEntry.onReturnKey = [this] {
        if (detail && tagEntry.getText().trim().isNotEmpty())
        {
            owner.core.db.addTag(detail->row.id, tagEntry.getText().trim());
            tagEntry.clear();
            owner.detailChanged();
        }
    };
    addAndMakeVisible(tagEntry);
    favourite = makeKey(*this, keys, {}, "Favourite (F)", "heart");
    favourite->onClick = [this] {
        if (detail)
        {
            owner.core.db.setFavourite(detail->row.id, ! detail->row.favourite);
            owner.detailChanged();
        }
    };
    pinBpm = makeKey(*this, keys, "SET BPM", "Correct the tempo (half, double, or a value)");
    pinBpm->getProperties().set(look::opensMenu, true);
    pinBpm->onClick = [this] {
        if (! detail)
            return;
        const double bpm = detail->row.bpm;
        const double hint = detail->row.hintBpm;
        juce::PopupMenu m;
        m.addItem(1, "Half: " + bpmText(bpm / 2), bpm > 0);
        m.addItem(2, "Double: " + bpmText(bpm * 2), bpm > 0);
        m.addItem(3, "As the file name says: " + bpmText(hint), hint > 0 && std::abs(hint - bpm) > 0.05);
        m.addItem(4, "Back to the analysis", detail->pinnedBpm > 0);
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(pinBpm), [this, bpm, hint](int r) {
            if (! detail || r == 0)
                return;
            const double v = r == 1 ? bpm / 2 : r == 2 ? bpm * 2 : r == 3 ? hint : 0.0;
            owner.core.db.pinBpm(detail->row.id, v);
            owner.detailChanged();
        });
    };
    pinKey = makeKey(*this, keys, "SET KEY", "Correct the key");
    pinKey->getProperties().set(look::opensMenu, true);
    pinKey->onClick = [this] {
        if (! detail)
            return;
        showKeyPicker(*pinKey, detail->pinnedKey, true, "Back to the analysis", [this](int k) {
            if (! detail || k < -1)
                return;
            owner.core.db.pinKey(detail->row.id, k);
            owner.detailChanged();
        });
    };
    collection = makeKey(*this, keys, "COLLECT", "Add to a collection");
    collection->getProperties().set(look::opensMenu, true);
    collection->onClick = [this] {
        if (! detail)
            return;
        juce::PopupMenu m;
        const auto cols = plainCollections(owner.core.db);
        for (std::size_t i = 0; i < cols.size(); ++i)
        {
            const bool in = std::find(detail->collections.begin(), detail->collections.end(), cols[i].id) != detail->collections.end();
            m.addItem(static_cast<int>(i) + 1, cols[i].name, true, in);
        }
        if (cols.empty())
            m.addItem(-1, "No collections yet: + COLLECTION in SOURCES", false);
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(collection), [this, cols](int r) {
            if (! detail || r <= 0)
                return;
            const auto id = cols[static_cast<std::size_t>(r - 1)].id;
            const bool in = std::find(detail->collections.begin(), detail->collections.end(), id) != detail->collections.end();
            if (in)
                owner.core.db.removeFromCollection(id, detail->row.id);
            else
                owner.core.db.addToCollection(id, detail->row.id);
            owner.detailChanged();
        });
    };
    reveal = makeKey(*this, keys, "SHOW IN " + link::fileManagerName().toUpperCase(), "Open the folder that holds this file", "folder");
    reveal->onClick = [this] {
        if (detail)
            detail->row.file.revealToUser();
    };
    showSample({});
}

void InspectorPanel::showSample(const std::optional<SampleRow>& row)
{
    detail = row ? owner.core.db.detail(row->id) : std::nullopt;
    for (auto* k : keys)
        k->setEnabled(detail.has_value());
    tagEntry.setEnabled(detail.has_value());
    tagChips.clear();
    facts.clear();
    if (detail)
    {
        const auto& r = detail->row;
        const auto conf = [](double c) { return c > 0 ? juce::String(juce::roundToInt(c * 100)) + "%" : juce::String(); };
        facts.push_back({ "FILE", r.name });
        facts.push_back({ "FOLDER", r.folder.isEmpty() ? juce::String("(top)") : r.folder });
        facts.push_back({ "FORMAT", detail->format + (detail->sampleRate > 0 ? ", " + juce::String(detail->sampleRate / 1000.0, 1) + " kHz" : juce::String())
                                      + (detail->channels == 1 ? ", mono" : detail->channels == 2 ? ", stereo" : "") });
        facts.push_back({ "LENGTH", juce::String(r.duration, 2) + " s, " + juce::File::descriptionOfSizeInBytes(detail->size) });
        if (r.status == SampleStatus::error)
            facts.push_back({ "ERROR", detail->error });
        if (r.type == 2)
        {
            facts.push_back({ "TEMPO", bpmText(r.bpm) + " BPM" + (detail->pinnedBpm > 0 ? "  (set by you)" : "  " + detail->bpmSource + " " + conf(detail->bpmConfidence)) });
            facts.push_back({ "BARS", juce::String(r.bars, r.bars == std::floor(r.bars) ? 0 : 1) });
        }
        if (r.key >= 0)
            facts.push_back({ "KEY", r.camelot + "  " + r.keyName + (detail->pinnedKey >= 0 ? "  (set by you)" : "  " + detail->keySource + " " + conf(detail->keyConfidence)) });
        if (r.rootMidi >= 0)
            facts.push_back({ "ROOT", noteText(r.rootMidi) + (std::abs(detail->tuningCents) >= 5 ? "  " + nuvo::analysis::centsText(r.rootMidi) : juce::String())
                                          + (r.key < 0 && detail->keySource.isNotEmpty() ? "  " + detail->keySource : juce::String()) + " " + conf(detail->rootConfidence)
                                          + (detail->rootConfidence < 0.6 ? "  (uncertain)" : juce::String()) });
        if (r.lowerMidi >= 0 && r.upperMidi >= 0)
        {
            const int semis = static_cast<int>(std::lround(r.upperMidi - r.lowerMidi));
            const juce::String interval = semis == 3 ? "minor third" : semis == 4 ? "major third" : semis == 5 ? "fourth" : semis == 7 ? "fifth"
                                          : semis == 8 ? "minor sixth" : semis == 9 ? "major sixth" : semis == 16 ? "major tenth"
                                                                                                            : juce::String(semis) + " semitones";
            facts.push_back({ "NOTES", noteText(r.lowerMidi) + " + " + noteText(r.upperMidi) + "  (" + interval + ")" });
        }
        if (r.chord >= 0)
            facts.push_back({ "CHORD", r.key < 0 && r.keyName.startsWith(rk::chordName(r.chord)) ? r.keyName : rk::chordName(r.chord) }); // "Cm7"
        if (r.hintBpm > 0 && r.bpmDisagrees)
            facts.push_back({ "NAME SAYS", bpmText(r.hintBpm) + " BPM" });
        const auto pcOf = [](double m) { return ((static_cast<int>(std::lround(m)) % 12) + 12) % 12; };
        const bool oneShotNote = r.type != 2 && r.key < 0;
        // A one-shot's name giving another note is shown even when it is no disagreement (a kick a semitone off).
        if (r.hintKey >= 0 && (r.keyDisagrees || (oneShotNote && r.rootMidi >= 0 && rk::keyTonic(r.hintKey) != pcOf(r.rootMidi))))
            facts.push_back({ "NAME SAYS", r.type != 2 && r.key < 0 ? rk::noteName(rk::keyTonic(r.hintKey)) // a one-shot's note
                                                                    : rk::camelotCode(r.hintKey) + "  " + rk::keyLongName(r.hintKey) });
        if (r.energyRaw > 0)
            facts.push_back({ "ENERGY", juce::String(owner.core.db.energyLevel(r.energyRaw)) + " / 10" });
        if (detail->genre.isNotEmpty())
            facts.push_back({ "GENRE", detail->genre });
        if (! detail->collections.empty())
        {
            juce::StringArray names;
            for (const auto& c : owner.core.db.collections())
                if (std::find(detail->collections.begin(), detail->collections.end(), c.id) != detail->collections.end())
                    names.add(c.name);
            facts.push_back({ "IN", names.joinIntoString(", ") });
        }
        favourite->getProperties().set(look::icon, r.favourite ? "heartOn" : "heart");
        favourite->setToggleState(r.favourite, juce::dontSendNotification);
        favourite->getProperties().set(look::litColour, static_cast<juce::int64>(theme::slotB.getARGB()));
        for (const auto& t : detail->userTags)
        {
            auto* chip = makeMenuKey(*this, tagChips, t, "Your tag. Click to remove; right-click for more.", "x");
            chip->onMenu = [this, chip, t] { showTagMenu(owner, chip, t, TagRole::user, detail ? detail->row.id : 0); };
            chip->getProperties().set(look::chip, true);
            chip->onClick = [this, t] {
                if (detail)
                {
                    owner.core.db.removeTag(detail->row.id, t);
                    owner.detailChanged();
                }
            };
        }
        for (const auto& t : detail->autoTags)
        {
            auto* chip = makeMenuKey(*this, tagChips, t,
                                     "Read from the file and folder names. Click to filter by it; right-click to hide it on this "
                                     "sample, rename or delete it.");
            chip->onMenu = [this, chip, t] { showTagMenu(owner, chip, t, TagRole::autoTag, detail ? detail->row.id : 0); };
            chip->getProperties().set(look::chip, true);
            chip->getProperties().set(look::dim, true);
            chip->onClick = [this, t] { filterByTag(owner, t, true); };
        }
        for (const auto& t : detail->hiddenTags)
        {
            auto* chip = makeKey(*this, tagChips, t, "Hidden on this sample (its names give it). Click to show it again.", "plus");
            chip->getProperties().set(look::chip, true);
            chip->getProperties().set(look::dim, true);
            chip->setAlpha(0.6f);
            chip->onClick = [this, t] {
                if (detail)
                {
                    owner.core.db.unhideTag(detail->row.id, t);
                    owner.detailChanged();
                }
            };
        }
        setTitle("INSPECTOR", {}, r.status == SampleStatus::pending ? "analysing" : juce::String());
    }
    else
        setTitle("INSPECTOR");
    resized();
    repaint();
}

void InspectorPanel::paint(juce::Graphics& g)
{
    Module::paint(g);
    if (! detail)
    {
        g.setFont(theme::medium(11.5f));
        g.setColour(theme::t3);
        g.drawText("Nothing selected", content().withHeight(40), juce::Justification::centred, false);
        return;
    }
    auto r = factsArea;
    for (const auto& [k, v] : facts)
    {
        auto line = r.removeFromTop(19);
        g.setFont(theme::caption(8.5f));
        g.setColour(theme::t2);
        g.drawText(k, line.removeFromLeft(80), juce::Justification::centredLeft, false);
        g.setFont(theme::medium(11.0f));
        g.setColour(k == "ERROR" ? theme::rec : k == "NAME SAYS" ? theme::cue : theme::t1);
        g.drawText(v, line, juce::Justification::centredLeft, true);
    }
    paintCaption(g, starsArea.withY(starsArea.getY() - 12).withHeight(10), "RATING");
    stars(g, starsArea.toFloat().withWidth(5 * 15.0f).withSizeKeepingCentre(5 * 15.0f, 14), detail->row.rating, theme::t1, theme::t3);
    paintCaption(g, tagEntry.getBounds().withY(tagEntry.getY() - 12).withHeight(10), "TAGS");
}

void InspectorPanel::mouseUp(const juce::MouseEvent& e)
{
    if (detail && starsArea.contains(e.getPosition()))
    {
        const int star = juce::jlimit(0, 5, (e.x - starsArea.getX()) / 15 + 1);
        owner.core.db.setRating(detail->row.id, star == detail->row.rating ? 0 : star);
        owner.detailChanged();
    }
}

void InspectorPanel::resized()
{
    auto r = content();
    reveal->setBounds(r.removeFromBottom(theme::keyHeight));
    r.removeFromBottom(6);
    auto edits = r.removeFromBottom(theme::keyHeight);
    const int w = (edits.getWidth() - 8) / 3;
    pinBpm->setBounds(edits.removeFromLeft(w));
    edits.removeFromLeft(4);
    pinKey->setBounds(edits.removeFromLeft(w));
    edits.removeFromLeft(4);
    collection->setBounds(edits);
    r.removeFromBottom(8);
    factsArea = r.removeFromTop(static_cast<int>(facts.size()) * 19);
    r.removeFromTop(18);
    auto starLine = r.removeFromTop(theme::keyHeight);
    favourite->setBounds(starLine.removeFromRight(30));
    starsArea = starLine;
    r.removeFromTop(18);
    tagEntry.setBounds(r.removeFromTop(26));
    r.removeFromTop(6);
    int x = r.getX(), y = r.getY();
    for (auto* chip : tagChips)
    {
        const int cw = juce::GlyphArrangement::getStringWidthInt(theme::semiBold(10.0f), chip->getButtonText()) + 20
                       + (chip->getProperties()[look::icon].toString().isNotEmpty() ? 19 : 0);
        if (x + cw > r.getRight())
        {
            x = r.getX();
            y += 26;
        }
        chip->setBounds(x, y, juce::jmin(cw, r.getWidth()), 22);
        chip->setVisible(y + 22 <= r.getBottom());
        x += cw + 5;
    }
}

// ======================================================================================================================
// Column divider
// ======================================================================================================================
ColumnDivider::ColumnDivider() { setMouseCursor(juce::MouseCursor::LeftRightResizeCursor); }

void ColumnDivider::paint(juce::Graphics& g)
{
    if (! dragging && ! isMouseOver())
        return;
    g.setColour(dragging ? theme::accent : theme::t3.withAlpha(0.6f));
    g.fillRoundedRectangle(getLocalBounds().toFloat().withSizeKeepingCentre(2.0f, getHeight() * 0.5f), 1.0f);
}

void ColumnDivider::mouseDown(const juce::MouseEvent&)
{
    dragging = true;
    if (onDragStart)
        onDragStart();
    repaint();
}

void ColumnDivider::mouseDrag(const juce::MouseEvent& e)
{
    if (onDrag)
        onDrag(e.getDistanceFromDragStartX());
}

void ColumnDivider::mouseUp(const juce::MouseEvent&)
{
    dragging = false;
    if (onDragEnd)
        onDragEnd();
    repaint();
}

void ColumnDivider::mouseDoubleClick(const juce::MouseEvent&)
{
    if (onReset)
        onReset();
}

// ======================================================================================================================
// The view
// ======================================================================================================================
BrowseView::BrowseView(AppCore& c) : core(c)
{
    filter = Filter::fromVar(juce::JSON::parse(core.session.settings().lastFilter));
    filter.limit = 500000;
    sources.revealCurrent();
    for (auto* m : std::initializer_list<juce::Component*> { &sources, &find, &results, &preview, &inspector, &leftDivider, &rightDivider })
        addAndMakeVisible(m);
    sourcesWidth = core.session.settings().sourcesWidth;
    inspectorWidth = core.session.settings().inspectorWidth;
    const auto save = [this] {
        core.session.settings().sourcesWidth = sourcesWidth;
        core.session.settings().inspectorWidth = inspectorWidth;
        core.session.saveSettings();
    };
    leftDivider.setTooltip("Drag to widen or narrow SOURCES (double-click: default width)");
    leftDivider.onDragStart = [this] { dragStartWidth = sourcesWidth; };
    leftDivider.onDrag = [this](int dx) {
        sourcesWidth = dragStartWidth + dx;
        clampColumns();
        resized();
    };
    leftDivider.onDragEnd = save;
    leftDivider.onReset = [this, save] {
        sourcesWidth = defaultSources;
        clampColumns();
        resized();
        save();
    };
    rightDivider.setTooltip("Drag to widen or narrow the INSPECTOR (double-click: default width)");
    rightDivider.onDragStart = [this] { dragStartWidth = inspectorWidth; };
    rightDivider.onDrag = [this](int dx) {
        inspectorWidth = dragStartWidth - dx; // dragging left widens it
        clampColumns(true);
        resized();
    };
    rightDivider.onDragEnd = save;
    rightDivider.onReset = [this, save] {
        inspectorWidth = defaultInspector;
        clampColumns(true);
        resized();
        save();
    };
    find.syncFromFilter();
    requery();
    startTimerHz(4);
}

BrowseView::~BrowseView() { saveFilter(); }

void BrowseView::saveFilter()
{
    auto f = filter;
    f.source = filter.source == Filter::Source::similar ? Filter::Source::all : filter.source;
    core.session.settings().lastFilter = juce::JSON::toString(f.toVar(), true);
}

bool BrowseView::fitsSession(const SampleRow& r) const
{
    const auto st = core.session.state();
    if (st.key < 0)
        return false;
    SourceAudio probe;
    probe.key = r.key;
    probe.camelot = r.camelot;
    probe.kind = r.kind;
    probe.rootMidi = r.rootMidi;
    probe.chord = r.chord;
    return (r.key >= 0 || r.rootMidi >= 0) && PlaybackEngine::keyShiftFor(probe, st.key) == 0;
}

void BrowseView::requery()
{
    filter.sessionKey = core.session.state().key;
    seenChanges = core.db.changeCount();
    results.setIds(core.db.queryIds(filter));
    juce::String where;
    switch (filter.source)
    {
        case Filter::Source::all: where = "All samples"; break;
        case Filter::Source::favourites: where = "Favourites"; break;
        case Filter::Source::recent: where = "Recently played"; break;
        case Filter::Source::dragged: where = "Dragged to DAW"; break;
        case Filter::Source::duplicates: where = "Duplicates"; break;
        case Filter::Source::similar:
            where = "Similar to " + (core.db.row(filter.sourceId) ? core.db.row(filter.sourceId)->name : juce::String("?"));
            break;
        case Filter::Source::root:
        case Filter::Source::folder:
            if (const auto r = core.db.root(filter.sourceId))
                where = r->name + (filter.folderPrefix.isNotEmpty() ? " / " + filter.folderPrefix : juce::String());
            break;
        case Filter::Source::collection:
            for (const auto& c : core.db.collections())
                if (c.id == filter.sourceId)
                    where = c.name;
            break;
    }
    results.setTitle("RESULTS", where, juce::String(results.count()));
    sources.refresh();
    find.refreshTags();
}

void BrowseView::filterChanged()
{
    requery();
    saveFilter();
}

void BrowseView::selectSource(Filter::Source s, juce::int64 id, const juce::String& folder)
{
    filter.source = s;
    filter.sourceId = id;
    filter.folderPrefix = folder;
    filterChanged();
}

void BrowseView::selectionChanged(const std::optional<SampleRow>& row, bool audition)
{
    selectedRow = row;
    preview.showSample(row);
    inspector.showSample(row);
    if (audition && row && row->online && row->status != SampleStatus::error)
        core.preview(*row);
}

void BrowseView::detailChanged()
{
    requery();
    selectedRow = results.selectedRow();
    inspector.showSample(selectedRow);
}

void BrowseView::timerCallback()
{
    const auto p = core.scanner.progress();
    const int total = core.db.countAll();
    const int pending = core.db.countPending();
    juce::String left = juce::String(total) + " samples";
    if (pending > 0)
        left << juce::String(juce::CharPointer_UTF8("  \xc2\xb7""  analysing ")) << pending;
    else if (p.scanning)
        left << juce::String(juce::CharPointer_UTF8("  \xc2\xb7""  scanning ")) << p.currentFolder;
    if (core.db.autoTagsStale())
        left << juce::String(juce::CharPointer_UTF8("  \xc2\xb7""  reading tags from names"));
    const auto st = core.session.state();
    juce::String right = st.linked ? "linked to " + st.host : juce::String("no DAW linked");
    if (st.underruns > 0)
        right << juce::String(juce::CharPointer_UTF8("  \xc2\xb7""  ")) << juce::String(st.underruns) << " dropouts";
    results.setStatus(left, right, pending > 0 && total > 0 ? 1.0f - static_cast<float>(pending) / static_cast<float>(total) : -1.0f);

    const bool keyMoved = st.key != lastSessionKey;
    lastSessionKey = st.key;
    if (core.db.changeCount() != seenChanges || (keyMoved && filter.fitsSession))
    {
        requery();
        if (selectedRow)
            if (const auto fresh = core.db.row(selectedRow->id); fresh && fresh->status != selectedRow->status)
            {
                selectedRow = fresh;
                preview.showSample(fresh);
                inspector.showSample(fresh);
            }
    }
    else if (keyMoved)
        results.repaintPlaying();
}

void BrowseView::paint(juce::Graphics& g) { g.fillAll(theme::background); }

void BrowseView::clampColumns(bool inspectorGivesWayFirst)
{
    sourcesWidth = juce::jmax(minSources, sourcesWidth);
    inspectorWidth = juce::jmax(minInspector, inspectorWidth);
    const int room = getWidth() - 12 - 12; // the margins and the two gaps
    if (room <= 0)
        return;
    // The middle keeps minMiddle: one side gives way, then (on a narrow window) the other.
    if (int over = sourcesWidth + inspectorWidth + minMiddle - room; over > 0)
    {
        int& first = inspectorGivesWayFirst ? inspectorWidth : sourcesWidth;
        int& second = inspectorGivesWayFirst ? sourcesWidth : inspectorWidth;
        const int firstMin = inspectorGivesWayFirst ? minInspector : minSources;
        const int secondMin = inspectorGivesWayFirst ? minSources : minInspector;
        const int fromFirst = juce::jmin(over, first - firstMin);
        first -= fromFirst;
        over -= fromFirst;
        second -= juce::jmin(over, second - secondMin);
    }
}

void BrowseView::resized()
{
    // On a narrower window the saved widths give way for now, but are kept for when there is room again.
    const int savedSources = sourcesWidth, savedInspector = inspectorWidth;
    clampColumns(rightDivider.isMouseButtonDown());
    auto r = getLocalBounds().reduced(6);
    sources.setBounds(r.removeFromLeft(sourcesWidth));
    leftDivider.setBounds(r.removeFromLeft(6).withTrimmedTop(8).withTrimmedBottom(8));
    inspector.setBounds(r.removeFromRight(inspectorWidth));
    rightDivider.setBounds(r.removeFromRight(6).withTrimmedTop(8).withTrimmedBottom(8));
    if (! leftDivider.isMouseButtonDown() && ! rightDivider.isMouseButtonDown())
    {
        sourcesWidth = savedSources;
        inspectorWidth = savedInspector;
    }
    find.setBounds(r.removeFromTop(120));
    r.removeFromTop(6);
    preview.setBounds(r.removeFromBottom(238));
    r.removeFromBottom(6);
    results.setBounds(r);
}
} // namespace nuvocrate
