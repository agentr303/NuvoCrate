#pragma once

// Watched folders and the analysis pool (NUVOCRATE_PLAN.md section 3, "Analysis jobs").
//
//  - A scan thread walks each watched root off the message thread (NuvoDeck DriveWatcher's rule: a sleeping drive must
//    never freeze the UI), compares size and modification time with the library, adds new files, marks changed ones for
//    analysis, and marks files that are gone as missing (their tags and ratings are kept for when they come back).
//    A new file that is a missing one moved or renamed (the same content) takes over the missing row, so it keeps its
//    tags, ratings, collections and readings, and is not analysed again (reconcileMoves).
//    It walks again every `rescanSeconds`, and at once after rescanNow().
//  - Workers (cores - 1) decode and analyse; results go to the library in batches (one transaction a quarter second).
//    The order: what the browser shows now (prioritise), then new folders, then the rest. The source files are only
//    ever read.

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#include <juce_audio_formats/juce_audio_formats.h>

#include "LibraryDatabase.h"

namespace nuvocrate
{
class Scanner
{
public:
    explicit Scanner(LibraryDatabase& db, int workerCount = 0);
    ~Scanner();

    void start();
    void stop();

    void rescanNow();
    juce::int64 addRoot(const juce::File& folder); // registers and scans it first
    void prioritise(const std::vector<juce::int64>& ids);
    void setTempoRangeLow(double low) { rangeLow.store(low); }
    void setRescanSeconds(int s) { rescanSeconds.store(juce::jmax(10, s)); }

    struct Progress
    {
        int queued = 0;
        int analysedThisSession = 0;
        bool scanning = false;
        juce::String currentFolder;
    };
    [[nodiscard]] Progress progress() const;

    // What the last walk of the folders found (shown in Settings, so RESCAN NOW visibly does something).
    struct ScanReport
    {
        bool done = false;          // false until the first walk finishes
        juce::Time finished;
        double seconds = 0.0;
        int folders = 0, files = 0; // watched folders walked, sample files seen
        int added = 0, changed = 0, missing = 0, reappeared = 0;
        int moved = 0;              // missing files found again at another path (moved or renamed)
        juce::StringArray offline;  // watched folders that could not be reached (drive unplugged, renamed, no access)
    };
    [[nodiscard]] ScanReport lastReport() const;
    [[nodiscard]] bool rescanPending() const { return rescanRequested.load() || scanning.load(); }

    // Blocks until every queued file is analysed and written (tests, the CLI). Returns false on timeout.
    bool waitUntilIdle(int timeoutMs);

    // Reads a file's content fingerprint: SHA-256 of its size, first and last 64 KiB (duplicates; NUVOCRATE_PLAN.md
    // section 4).
    static juce::String fingerprint(const juce::File& file);

private:
    void scanLoop();
    void workerLoop();
    struct FoundFile // a file the walk added a row for
    {
        juce::int64 id = 0, size = 0, mtime = 0;
        juce::String name;
        juce::File file;
    };
    void scanRoot(const Root& root, ScanReport& report, std::vector<FoundFile>& found, std::set<juce::int64>& goneNow);
    // Matches the walk's new files with missing ones: the same content (whole-file hash), preferring the same name; or,
    // for a missing row that was never hashed, the same name, size and modification time.
    void reconcileMoves(const std::vector<FoundFile>& found, const std::set<juce::int64>& goneNow, ScanReport& report);
    void enqueuePending();
    void flushResults();

    LibraryDatabase& db;
    int numWorkers;
    mutable std::mutex reportMutex;
    ScanReport report;
    std::atomic<bool> running { false }, stopFlag { false }, rescanRequested { true };
    std::atomic<double> rangeLow { 88.0 };
    std::atomic<int> rescanSeconds { 120 };
    std::thread scanThread;
    std::vector<std::thread> workers;

    mutable std::mutex queueMutex;
    std::condition_variable queueCv, scanCv;
    std::deque<juce::int64> priority, normal;
    std::set<juce::int64> queuedIds, inFlight;
    juce::int64 priorityRoot = 0;

    std::mutex resultsMutex;
    std::vector<LibraryDatabase::AnalysisResult> results;

    std::atomic<int> analysed { 0 };
    std::atomic<bool> scanning { false };
    mutable std::mutex folderMutex;
    juce::String currentFolder;
};
} // namespace nuvocrate
