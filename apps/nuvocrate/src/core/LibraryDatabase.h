#pragma once

// The library (NUVOCRATE_PLAN.md section 4): one SQLite database per computer, in the app's data folder (decision 4),
// with drive-relative paths. A sample is stored as (volume, path relative to that volume's root): the volume is known
// by its serial number, so a drive that comes back as another letter keeps every row, tag and rating. Samples on a
// drive that isn't mounted are kept and shown as offline. Nothing here ever writes to a sample file.
//
// Thread safety: one connection behind a mutex; every public method may be called from any thread. Analysis results
// are written in batches (one transaction) by the scanner's writer.

#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <vector>

#include <juce_core/juce_core.h>

#include <nuvo/analysis/SampleAnalyzer.h>
#include <nuvo/analysis/SampleHints.h>

struct sqlite3;
struct sqlite3_stmt;

#include "Wave.h"

namespace nuvocrate
{
enum class SampleStatus { pending = 0, ok = 1, error = 2, missing = 3 };

// A sample as the browser lists it (no blobs).
struct SampleRow
{
    juce::int64 id = 0;
    juce::String name, folder; // file name; folder under its watched root ("Drums/Loops")
    juce::File file;           // absolute, on the volume's current root (invalid when the volume is offline)
    bool online = true;
    SampleStatus status = SampleStatus::pending;
    int type = 0, kind = 0;    // nuvo::analysis::SampleType / SampleKind
    double bpm = 0.0, bars = 0.0, duration = 0.0;
    int key = -1;              // rk key index
    juce::String keyName, camelot;
    double rootMidi = -1.0;
    double rootConfidence = 0.0; // under 0.6: a root to go by, shown as uncertain
    double lowerMidi = -1.0, upperMidi = -1.0; // a one-shot of two notes: both (the root is one of them)
    int chord = -1;
    double energyRaw = 0.0, percussiveness = 0.0;
    int rating = 0;
    bool favourite = false;
    bool bpmDisagrees = false, keyDisagrees = false;
    double hintBpm = 0.0;
    int hintKey = -1;          // the name's key; on a one-shot also a bare note (its major index: the pitch class)
    juce::String tags;         // "Bass, Rolling"
    juce::int64 rootId = 0;
};

// Everything the inspector and the players need about one sample.
struct SampleDetail
{
    SampleRow row;
    juce::String format, error, bpmSource, keySource;
    double sampleRate = 0.0, bpmConfidence = 0.0, keyConfidence = 0.0, rootConfidence = 0.0, tuningCents = 0.0, beatOne = 0.0;
    int channels = 0;
    juce::int64 size = 0;
    std::vector<double> onsets;
    std::array<std::uint8_t, 256> overview {};
    std::array<float, 32> features {};
    juce::StringArray userTags, autoTags;
    juce::StringArray hiddenTags; // auto tags the user took off this sample
    juce::String genre;           // as the file's own metadata gives it ("Organic House / Progressive House")
    std::vector<juce::int64> collections;
    double pinnedBpm = 0.0;
    int pinnedKey = -1;
};

struct Root
{
    juce::int64 id = 0;
    juce::int64 volumeId = 0;
    juce::String relPath;     // the root's own path on its volume
    juce::File folder;
    juce::String name;
    bool online = true;
    int count = 0;
};

struct Collection
{
    juce::int64 id = 0;
    juce::String name;
    juce::uint32 colour = 0;
    juce::String smartQuery; // JSON of a Filter; empty for a plain collection
    int count = 0;
};

// The browser's filter (FIND).
struct Filter
{
    enum class Source { all, root, folder, collection, favourites, recent, dragged, duplicates, similar };
    Source source = Source::all;
    juce::int64 sourceId = 0;    // root / collection id; the sample for "similar"
    juce::String folderPrefix;   // with Source::folder (under sourceId's root)
    juce::String text;           // full-text search over name, folders and tags
    int type = 0;                // 0 all, 1 one-shots, 2 loops
    double bpmMin = 0.0, bpmMax = 0.0; // 0: open
    int key = -1;                // a key index to match exactly (with its relative)
    bool fitsSession = false;
    int sessionKey = -1;
    std::set<int> bars;          // whole bars; empty: any
    int energyMin = 0, energyMax = 0; // 1..10 levels; 0: open
    juce::StringArray tags;      // every one must be on the sample
    juce::String sortColumn = "name";
    bool sortAscending = true;
    int limit = 20000;

    [[nodiscard]] juce::var toVar() const;
    static Filter fromVar(const juce::var&);
};

class LibraryDatabase
{
public:
    LibraryDatabase();
    ~LibraryDatabase();

    bool open(const juce::File& file);
    void close();
    [[nodiscard]] bool isOpen() const { return db != nullptr; }
    [[nodiscard]] juce::String lastError() const;

    // ---- Volumes and paths ----
    // Re-reads which volumes are mounted (and where). Call at start and when drives change.
    void refreshVolumes();
    struct Location
    {
        juce::int64 volumeId = 0;
        juce::String relPath; // '/' separated, from the volume root
    };
    std::optional<Location> locate(const juce::File& file); // registers the volume when new
    [[nodiscard]] juce::File resolve(juce::int64 volumeId, const juce::String& relPath) const;

    // Runs `fn` inside one transaction (batches of scanner writes). Re-entrant.
    void transaction(const std::function<void()>& fn);

    // ---- Roots ----
    juce::int64 addRoot(const juce::File& folder);
    void removeRoot(juce::int64 id); // forgets its samples too
    std::vector<Root> roots();
    std::optional<Root> root(juce::int64 id);
    // Every folder under a root that holds samples, with the samples directly in it ("" for the root itself; not
    // counting its subfolders'). The sources tree is built from these, to any depth.
    std::vector<std::pair<juce::String, int>> folderCounts(juce::int64 rootId);

    // ---- Scanning ----
    struct Known
    {
        juce::int64 id, size, mtime;
        int version;
        SampleStatus status;
    };
    // Every sample under a root, by relative path.
    std::map<juce::String, Known> knownUnder(juce::int64 rootId);
    // Adds or updates a file's row (pending analysis when new or changed). Returns its id.
    juce::int64 upsertFile(juce::int64 rootId, const Location& loc, const juce::String& folder, const juce::String& name,
                           juce::int64 size, juce::int64 mtime, bool changed);
    void markMissing(const std::vector<juce::int64>& ids);
    void requestReanalysis(juce::int64 id); // analysed again on the next pass
    void markPresent(const std::vector<juce::int64>& ids);
    // Samples marked missing, by size: what a moved or renamed file is matched against (Scanner::reconcileMoves).
    // `file` is where it used to be (juce::File() when its drive is not connected).
    struct MissingFile
    {
        juce::int64 id = 0, size = 0, mtime = 0;
        juce::String name, hash;
        juce::File file;
    };
    std::multimap<juce::int64, MissingFile> missingBySize();
    // A file found at a new path is one that went missing: the old row takes the new path and keeps everything on it
    // (tags, rating, favourite, collections, pins, play history, readings), and the row just made for the new path is
    // dropped. If the new name or folders read differently (another tempo, key or tags in the name), the sample is
    // analysed again; user data is kept either way. Returns false, changing nothing, unless `oldId` is missing and
    // `newId` is a new, not yet analysed row.
    bool relocate(juce::int64 oldId, juce::int64 newId);
    // Ids waiting for analysis (pending, or analysed by an older version), new folders first.
    std::vector<juce::int64> pendingAnalysis(int limit = 1000000);
    // Analysed samples still without a duplicate hash (libraries from before v3), and storing those hashes.
    // Ids above `afterId`, in order; a file on a drive that is not connected comes back as juce::File().
    std::vector<std::pair<juce::int64, juce::File>> unhashed(juce::int64 afterId, int limit);
    void setHashes(const std::vector<std::pair<juce::int64, juce::String>>& hashes);
    // Samples analysed before the waveform had a colour (schema v4), and storing it.
    std::vector<std::pair<juce::int64, juce::File>> untoned(juce::int64 afterId, int limit);
    void setTones(const std::vector<std::pair<juce::int64, std::array<std::uint8_t, 256>>>& tones);

    struct AnalysisResult
    {
        juce::int64 id = 0;
        nuvo::analysis::SampleInfo info;
        juce::String format;
        juce::String hash;
    };
    void storeAnalyses(const std::vector<AnalysisResult>& results); // one transaction

    // ---- Browsing ----
    std::vector<SampleRow> query(const Filter& filter);
    // The same search as ids only (cheap: the browser loads rows as they scroll into view, with rows()).
    std::vector<juce::int64> queryIds(const Filter& filter);
    std::vector<SampleRow> rows(const std::vector<juce::int64>& ids); // in the order given; missing ids left out
    std::optional<SampleDetail> detail(juce::int64 id);
    std::optional<SampleRow> row(juce::int64 id);
    Wave wave(juce::int64 id);
    int countAll();
    int countPending();

    // Energy levels 1..10 against the whole library (NuvoDeck's percentile rule).
    int energyLevel(double raw);

    // ---- User data ----
    void setRating(juce::int64 id, int rating);
    void setFavourite(juce::int64 id, bool favourite);
    void notePlayed(juce::int64 id);
    void noteDragged(juce::int64 id);
    void addTag(juce::int64 id, const juce::String& tag);
    void removeTag(juce::int64 id, const juce::String& tag); // a user tag; an auto tag of the same name stays
    // Takes an auto tag off one sample, and keeps it off when the names are read again; unhideTag gives it back.
    void hideTag(juce::int64 id, const juce::String& tag);
    void unhideTag(juce::int64 id, const juce::String& tag);
    juce::StringArray allTags(int limit = 60, const juce::String& group = {}); // most used first; one group ("sound", ...) or all
    juce::String tagGroup(const juce::String& tag); // "sound", "role", "feel", "genre" or "other"
    int tagUseCount(const juce::String& tag);
    // Across the library: user tags, hidden marks and smart collections' filters move to `to` (merged when `to` exists),
    // and so do auto tags already given. (What the names give in future follows the dictionary: AppCore adds the
    // rename there.) deleteTag takes the tag off every sample and out of smart collections.
    void renameTag(const juce::String& from, const juce::String& to);
    void deleteTag(const juce::String& tag);

    // ---- Auto tags ----
    // The words -> tags dictionary. Auto tags are read from a file's name and folders when the scanner first sees it
    // (no analysis needed). When the dictionary differs from the one the library was last tagged with, every sample is
    // read again, a batch at a time (retagSome, called by the scanner), keeping user and hidden tags.
    void setTagDictionary(const nuvo::analysis::TagDictionary& dictionary);
    [[nodiscard]] bool autoTagsStale() const { return retagPending.load(); }
    bool retagSome(int batch = 500); // true while there is more to do
    void retagAll();

    // ---- Genres from the files' own metadata (WAV INFO, ID3, Vorbis comments) ----
    // Samples whose metadata hasn't been read (new, changed, or from before schema v7), and storing what was read ("" for
    // none). A genre gives auto tags in the "genre" group; a file on a drive that is not connected comes back as File().
    std::vector<std::pair<juce::int64, juce::File>> ungenred(juce::int64 afterId, int limit);
    void setGenres(const std::vector<std::pair<juce::int64, juce::String>>& genres);
    void pinBpm(juce::int64 id, double bpm);   // 0 unpins
    void pinKey(juce::int64 id, int key);      // -1 unpins

    std::vector<Collection> collections();
    juce::int64 createCollection(const juce::String& name, juce::uint32 colour, const juce::String& smartQuery = {});
    void renameCollection(juce::int64 id, const juce::String& name);
    void deleteCollection(juce::int64 id);
    void addToCollection(juce::int64 collection, juce::int64 sample);
    void removeFromCollection(juce::int64 collection, juce::int64 sample);

    // ---- Similar (phase 4) ----
    // The samples nearest `id` by their feature vectors (standardised over the library), nearest first.
    std::vector<std::pair<juce::int64, float>> similarTo(juce::int64 id, int count = 100);

    // Groups of identical files (same content hash), each sorted by id.
    std::vector<std::vector<juce::int64>> duplicateGroups();

    // Change counter: bumped by every write, so views can tell when to re-query.
    [[nodiscard]] juce::int64 changeCount() const { return changes.load(); }
    // Bumped only when files come, go or move (roots, scans), not by analysis or user data: the folder tree is rebuilt
    // on this, so a scan's stream of analysis results doesn't rebuild it.
    [[nodiscard]] juce::int64 structureChangeCount() const { return structureChanges.load(); }

    // Plain export of every row (transparency, NUVOCRATE_PLAN.md section 4).
    bool exportJson(const juce::File& file);

private:
    bool exec(const char* sql);
    bool migrate();
    void bump() { changes.fetch_add(1); }
    void bumpStructure() { structureChanges.fetch_add(1); changes.fetch_add(1); }
    juce::int64 tagId(const juce::String& tag, const juce::String& groupHint = {});
    // The auto tags from the names and the genre, less hidden and user tags. True when they changed.
    bool applyAutoTags(juce::int64 sample, const juce::String& folder, const juce::String& name, const juce::String& genre);
    bool applyAutoTags(juce::int64 sample);
    void refreshTagGroups(); // after the dictionary changes
    void rewriteSmartTags(const juce::String& from, const juce::String& to); // "" removes
    juce::String metaValue(const juce::String& key);
    void setMetaValue(const juce::String& key, const juce::String& value);
    void refreshFts(juce::int64 sample);
    SampleRow readRow(sqlite3_stmt*) const;
    std::vector<SampleRow> select(const Filter&, std::vector<juce::int64>* idsOnly);
    void loadEnergyIfNeeded();
    void loadFeaturesIfNeeded();

    mutable std::recursive_mutex mutex;
    sqlite3* db = nullptr;
    std::map<juce::int64, juce::File> volumeRoots;       // volume id -> current root (mounted only)
    std::map<juce::int64, juce::int64> serialToVolume;
    std::atomic<juce::int64> changes { 0 }, structureChanges { 0 };
    nuvo::analysis::TagDictionary tagDictionary;
    std::atomic<bool> retagPending { false };
    juce::int64 retagCursor = 0;
    std::vector<double> sortedEnergy;
    juce::int64 energyAt = -1;
    struct FeatureCache
    {
        std::vector<juce::int64> ids;
        std::vector<float> values; // ids.size() x 32, standardised
        juce::int64 at = -1;
    } featureCache;
};

juce::String folderOf(const juce::String& relToRoot); // "Drums/Loops/x.wav" -> "Drums/Loops"
} // namespace nuvocrate
