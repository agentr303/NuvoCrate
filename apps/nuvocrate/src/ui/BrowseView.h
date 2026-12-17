#pragma once

#include <map>
#include <set>
#include <unordered_map>

// BROWSE (NUVOCRATE_PLAN.md section 5, items 2-6): sources on the left; find, results and preview in the middle;
// the inspector on the right.

#include "../AppCore.h"
#include "Widgets.h"

namespace nuvocrate
{
class BrowseView;

// ---- Sources ---------------------------------------------------------------------------------------------------------
class SourcesPanel : public Module, private juce::ListBoxModel
{
public:
    explicit SourcesPanel(BrowseView& owner);
    void refresh();
    void resized() override;
    // Opens the tree down to the current folder (and the folder itself), so it can be seen.
    void revealCurrent();
    // Keys while the list has focus: up / down move through the sources; right opens a folder (or steps into it), left
    // closes it (or steps out to its parent).
    bool keyPressed(const juce::KeyPress& k) override;

private:
    struct Item
    {
        enum Kind { header, source } kind = source;
        juce::String text;
        int count = -1;
        int depth = 0;                 // folders: 0 a watched root, 1 its folders, 2 theirs...
        Filter::Source src = Filter::Source::all;
        juce::int64 id = 0;
        juce::String folder;           // the path under the root ("Drums/Loops")
        bool hasChildren = false, expanded = false;
        juce::Colour swatch = juce::Colours::transparentBlack;
        bool offline = false;
        juce::String icon; // headers
    };
    // A root's folders (from LibraryDatabase::folderCounts): each folder's subfolders (natural order) and its samples
    // with its subfolders'. Rebuilt when files come, go or move.
    struct FolderTree
    {
        std::map<juce::String, juce::StringArray> children; // "" is the root
        std::map<juce::String, int> total;
    };
    int getNumRows() override { return static_cast<int>(items.size()); }
    void paintListBoxItem(int row, juce::Graphics&, int w, int h, bool selected) override;
    void listBoxItemClicked(int row, const juce::MouseEvent&) override;
    void selectedRowsChanged(int row) override;
    void showRootMenu(const Item& item);
    void showCollectionMenu(const Item& item);
    void addFolder();
    bool isCurrent(const Item& item) const;
    const FolderTree& tree(juce::int64 rootId);
    void addFolderItems(juce::int64 rootId, const FolderTree& t, const juce::String& parent, int depth);
    static juce::String expandKey(juce::int64 rootId, const juce::String& folder) { return juce::String(rootId) + "|" + folder; }
    void setExpanded(const Item& item, bool open);
    void choose(const Item& item);  // select it as the source, and open it
    int chevronRight(const Item& item) const { return 8 + item.depth * 14 + 14; } // x where the chevron's hit area ends
    int currentRow() const;

    BrowseView& owner;
    std::vector<Item> items;
    juce::ListBox list;
    juce::OwnedArray<juce::TextButton> keys;
    juce::TextButton *addFolderKey = nullptr, *newCollection = nullptr;
    std::unique_ptr<juce::FileChooser> chooser;
    std::set<juce::String> expanded;  // expandKey()s
    std::map<juce::int64, FolderTree> trees;
    juce::int64 treesAt = -1;         // LibraryDatabase::structureChangeCount when built
    bool syncingSelection = false;
    int lastKeyboardRow = -1;
};

// ---- Find ------------------------------------------------------------------------------------------------------------
class FindPanel : public Module
{
public:
    explicit FindPanel(BrowseView& owner);
    void refreshTags();
    void syncFromFilter();
    void resized() override;
    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;

private:
    void changed();
    BrowseView& owner;
    juce::TextEditor search;
    Tray type { { "ALL", "LOOPS", "ONE-SHOTS" } };
    Tray tagGroup { { "ALL", "SOUND", "ROLE", "FEEL", "GENRE", "OTHER" } };
    juce::String groupShown; // "" all, else a group id ("sound", ...)
    juce::TextEditor bpmMin, bpmMax;
    juce::OwnedArray<juce::TextButton> keys, barKeys, tagChips;
    juce::TextButton *keyButton = nullptr, *fits = nullptr, *energy = nullptr, *clear = nullptr, *save = nullptr;
    juce::Component tagRow;
    struct Cap
    {
        juce::Rectangle<int> r;
        juce::String text;
    };
    std::vector<Cap> caps;
};

// ---- Results ---------------------------------------------------------------------------------------------------------
class ResultsPanel : public Module, private juce::TableListBoxModel
{
public:
    explicit ResultsPanel(BrowseView& owner);
    // Every match as an id; rows are loaded from the library as they come into view (a 100k library stays quick).
    void setIds(std::vector<juce::int64> ids);
    [[nodiscard]] int count() const { return static_cast<int>(ids.size()); }
    [[nodiscard]] const SampleRow* rowAt(int row) const;
    void selectId(juce::int64 id);
    [[nodiscard]] std::optional<SampleRow> selectedRow() const;
    void repaintPlaying() { table.repaint(); }
    void setStatus(const juce::String& left, const juce::String& right, float progress);
    void resized() override;
    void paint(juce::Graphics& g) override;
    bool keyPressed(const juce::KeyPress& k) override;
    void focusTable() { table.grabKeyboardFocus(); }

private:
    int getNumRows() override { return count(); }
    void paintRowBackground(juce::Graphics&, int row, int w, int h, bool selected) override;
    void paintCell(juce::Graphics&, int row, int column, int w, int h, bool selected) override;
    void cellClicked(int row, int column, const juce::MouseEvent&) override;
    void cellDoubleClicked(int row, int column, const juce::MouseEvent&) override;
    void selectedRowsChanged(int lastRow) override;
    void sortOrderChanged(int column, bool forwards) override;
    void returnKeyPressed(int row) override;
    juce::var getDragSourceDescription(const juce::SparseSet<int>&) override;
    void showRowMenu(int row);

    BrowseView& owner;
    std::vector<juce::int64> ids;
    mutable std::unordered_map<juce::int64, SampleRow> cache;
    juce::TableListBox table;
    juce::String statusLeft, statusRight;
    float statusProgress = -1.0f;
    bool suppressAudition = false;
};

// ---- Preview ---------------------------------------------------------------------------------------------------------
class DragHandle : public juce::Component, public juce::SettableTooltipClient
{
public:
    std::function<juce::StringArray()> render; // files to drag (rendered on the drag's start)
    juce::String label = "DRAG";
    void paint(juce::Graphics& g) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent&) override { dragging = false; }

private:
    bool dragging = false;
};

class PreviewPanel : public Module, private juce::Timer
{
public:
    explicit PreviewPanel(BrowseView& owner);
    void showSample(const std::optional<SampleRow>& row);
    void resized() override;
    void paint(juce::Graphics& g) override;

private:
    void timerCallback() override;
    void pushSettings();
    BrowseView& owner;
    WaveView wave;
    juce::OwnedArray<juce::TextButton> keys;
    juce::TextButton *playKey = nullptr, *reverse = nullptr, *loop = nullptr;
    std::array<juce::TextButton*, 4> toLayer {};
    Well tempoLine, keyLine, transpose { true };
    juce::Slider level;
    DragHandle drag;
    std::optional<SampleRow> shown;
    int userTranspose = 0;
};

// ---- Inspector -------------------------------------------------------------------------------------------------------
class InspectorPanel : public Module
{
public:
    explicit InspectorPanel(BrowseView& owner);
    void showSample(const std::optional<SampleRow>& row);
    void resized() override;
    void paint(juce::Graphics& g) override;
    void mouseUp(const juce::MouseEvent& e) override;

private:
    BrowseView& owner;
    std::optional<SampleDetail> detail;
    juce::TextEditor tagEntry;
    juce::OwnedArray<juce::TextButton> keys, tagChips;
    juce::TextButton *reveal = nullptr, *favourite = nullptr, *pinBpm = nullptr, *pinKey = nullptr, *collection = nullptr;
    juce::Rectangle<int> starsArea;
    std::vector<std::pair<juce::String, juce::String>> facts;
    juce::Rectangle<int> factsArea;
};

// ---- A column divider -------------------------------------------------------------------------------------------------
// The gap between two columns: drag it to move the edge, double-click it for the default. Lights while hovered.
class ColumnDivider : public juce::Component, public juce::SettableTooltipClient
{
public:
    ColumnDivider();
    std::function<void(int deltaX)> onDrag;  // from where the drag started
    std::function<void()> onDragStart, onDragEnd, onReset;
    void paint(juce::Graphics& g) override;
    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;

private:
    bool dragging = false;
};

// ---- The view --------------------------------------------------------------------------------------------------------
class BrowseView : public juce::Component, private juce::Timer
{
public:
    explicit BrowseView(AppCore& core);
    ~BrowseView() override;

    AppCore& core;
    Filter filter;

    void requery();             // the filter or the library changed
    void filterChanged();       // the find panel edited `filter`
    void selectSource(Filter::Source s, juce::int64 id = 0, const juce::String& folder = {});
    void selectionChanged(const std::optional<SampleRow>& row, bool audition);
    void detailChanged();       // a rating, tag, pin... changed for the selected sample
    [[nodiscard]] std::optional<SampleRow> selected() const { return selectedRow; }
    [[nodiscard]] bool fitsSession(const SampleRow& r) const;
    void saveFilter();

    void resized() override;
    void paint(juce::Graphics& g) override;

    SourcesPanel sources { *this };
    FindPanel find { *this };
    ResultsPanel results { *this };
    PreviewPanel preview { *this };
    InspectorPanel inspector { *this };

private:
    // The side columns' widths, clamped so the middle keeps its room (minimums below), and saved with the settings.
    static constexpr int minSources = 160, minInspector = 200, minMiddle = 460;
    static constexpr int defaultSources = 236, defaultInspector = 286;
    void clampColumns(bool inspectorGivesWayFirst = false); // the column being dragged stops; else SOURCES gives way first
    ColumnDivider leftDivider, rightDivider;
    int sourcesWidth = defaultSources, inspectorWidth = defaultInspector;
    int dragStartWidth = 0;

    void timerCallback() override;
    juce::int64 seenChanges = -1;
    int lastSessionKey = -2;
    std::optional<SampleRow> selectedRow;
};

juce::String bpmText(double bpm);
juce::String noteText(double midi);
} // namespace nuvocrate
