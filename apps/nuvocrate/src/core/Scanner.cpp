#include "Scanner.h"

#include <juce_cryptography/juce_cryptography.h>

#include <nuvo/analysis/SampleFile.h>
#include <nuvo/analysis/TextMetadata.h>

namespace nuvocrate
{
Scanner::Scanner(LibraryDatabase& database, int workerCount)
    : db(database),
      numWorkers(workerCount > 0 ? workerCount : juce::jmax(1, juce::SystemStats::getNumCpus() - 1))
{
}

Scanner::~Scanner() { stop(); }

void Scanner::start()
{
    if (running.exchange(true))
        return;
    stopFlag = false;
    scanThread = std::thread([this] { scanLoop(); });
    for (int i = 0; i < numWorkers; ++i)
        workers.emplace_back([this] { workerLoop(); });
}

void Scanner::stop()
{
    if (! running.exchange(false))
        return;
    stopFlag = true;
    queueCv.notify_all();
    scanCv.notify_all();
    if (scanThread.joinable())
        scanThread.join();
    for (auto& w : workers)
        if (w.joinable())
            w.join();
    workers.clear();
    flushResults();
}

void Scanner::rescanNow()
{
    rescanRequested = true;
    scanCv.notify_all();
}

juce::int64 Scanner::addRoot(const juce::File& folder)
{
    const auto id = db.addRoot(folder);
    {
        std::scoped_lock lock(queueMutex);
        priorityRoot = id;
    }
    rescanNow();
    return id;
}

void Scanner::prioritise(const std::vector<juce::int64>& ids)
{
    std::scoped_lock lock(queueMutex);
    // Only ids already waiting are moved forward (an analysed sample is not queued again).
    std::deque<juce::int64> front;
    for (auto id : ids)
        if (queuedIds.count(id) != 0)
        {
            front.push_back(id);
            normal.erase(std::remove(normal.begin(), normal.end(), id), normal.end());
        }
    for (auto id : priority)
        if (std::find(front.begin(), front.end(), id) == front.end())
            front.push_back(id);
    priority = std::move(front);
    queueCv.notify_all();
}

Scanner::ScanReport Scanner::lastReport() const
{
    std::scoped_lock lock(reportMutex);
    return report;
}

Scanner::Progress Scanner::progress() const
{
    Progress p;
    {
        std::scoped_lock lock(queueMutex);
        p.queued = static_cast<int>(queuedIds.size() + inFlight.size());
    }
    p.analysedThisSession = analysed.load();
    p.scanning = scanning.load();
    std::scoped_lock lock(folderMutex);
    p.currentFolder = currentFolder;
    return p;
}

bool Scanner::waitUntilIdle(int timeoutMs)
{
    const auto until = juce::Time::getMillisecondCounter() + static_cast<juce::uint32>(timeoutMs);
    while (juce::Time::getMillisecondCounter() < until)
    {
        bool idle = false;
        {
            std::scoped_lock lock(queueMutex);
            idle = queuedIds.empty() && inFlight.empty() && ! scanning.load() && ! rescanRequested.load() && ! db.autoTagsStale();
        }
        if (idle)
        {
            flushResults();
            std::scoped_lock lock(resultsMutex);
            if (results.empty())
                return true;
        }
        juce::Thread::sleep(20);
    }
    return false;
}

juce::String Scanner::fingerprint(const juce::File& file)
{
    // The whole file: only byte-identical files are duplicates. (Hashing just its ends matched different samples of
    // one length that start and end in silence.) The analysis has just read the file, so it is in the OS cache.
    juce::FileInputStream in(file);
    if (! in.openedOk())
        return {};
    return juce::SHA256(in, -1).toHexString();
}

// ---- Scanning --------------------------------------------------------------------------------------------------------
void Scanner::scanLoop()
{
    juce::Thread::setCurrentThreadName("NuvoCrate scan");
    auto lastScan = std::chrono::steady_clock::now() - std::chrono::hours(1);
    while (! stopFlag)
    {
        // The tag dictionary changed (or the library was tagged by an older one): read every name again, a batch at a
        // time for up to a fifth of a second, so the browser's queries get the library in between.
        if (db.autoTagsStale())
        {
            const auto sliceEnd = juce::Time::getMillisecondCounter() + 200;
            while (! stopFlag && db.retagSome(250) && juce::Time::getMillisecondCounter() < sliceEnd)
                juce::Thread::yield();
        }
        const bool due = std::chrono::steady_clock::now() - lastScan > std::chrono::seconds(rescanSeconds.load());
        if (rescanRequested.exchange(false) || due)
        {
            scanning = true;
            db.refreshVolumes();
            auto all = db.roots();
            juce::int64 first = 0;
            {
                std::scoped_lock lock(queueMutex);
                first = priorityRoot;
                priorityRoot = 0;
            }
            std::stable_sort(all.begin(), all.end(), [first](const Root& a, const Root& b) { return (a.id == first) > (b.id == first); });
            ScanReport walk;
            std::vector<FoundFile> found;
            std::set<juce::int64> goneNow;
            const auto started = juce::Time::getMillisecondCounterHiRes();
            for (const auto& root : all)
            {
                if (stopFlag)
                    break;
                if (root.online && root.folder.isDirectory())
                {
                    scanRoot(root, walk, found, goneNow);
                    ++walk.folders;
                }
                else
                    walk.offline.add(root.name.isNotEmpty() ? root.name : root.folder.getFullPathName());
            }
            // After every folder is walked: a pack can move from one watched folder to another.
            if (! stopFlag)
                reconcileMoves(found, goneNow, walk);
            walk.done = true;
            walk.finished = juce::Time::getCurrentTime();
            walk.seconds = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
            {
                std::scoped_lock rl(reportMutex);
                report = walk;
            }
            enqueuePending();
            // Hashes for samples analysed before whole-file hashing (a library from before schema v3).
            // A drive that is not connected is left for a later scan.
            juce::int64 after = 0;
            for (auto batch = db.unhashed(after, 200); ! batch.empty() && ! stopFlag; batch = db.unhashed(after, 200))
            {
                std::vector<std::pair<juce::int64, juce::String>> hashes;
                for (const auto& [id, file] : batch)
                {
                    after = id;
                    if (stopFlag)
                        break;
                    if (file != juce::File() && file.existsAsFile())
                        hashes.emplace_back(id, fingerprint(file));
                }
                db.setHashes(hashes);
            }
            // The waveform's colour for samples analysed before it had one (a library from before schema v4).
            {
                juce::AudioFormatManager formats;
                formats.registerBasicFormats();
                after = 0;
                for (auto batch = db.untoned(after, 50); ! batch.empty() && ! stopFlag; batch = db.untoned(after, 50))
                {
                    std::vector<std::pair<juce::int64, std::array<std::uint8_t, 256>>> tones;
                    for (const auto& [id, file] : batch)
                    {
                        after = id;
                        if (stopFlag)
                            break;
                        if (file == juce::File() || ! file.existsAsFile())
                            continue; // offline: next scan
                        const auto decoded = nuvo::analysis::decodeSample(formats, file, nuvo::analysis::AnalysisOptions {}.maxSeconds);
                        tones.emplace_back(id, decoded.ok ? nuvo::analysis::makeTone(decoded.audio, decoded.sampleRate)
                                                          : std::array<std::uint8_t, 256> {});
                    }
                    db.setTones(tones);
                }
            }
            // Genres from the files' own metadata (headers only, no audio): new and changed files, and libraries from
            // before schema v7. A drive that is not connected is left for a later scan.
            after = 0;
            for (auto batch = db.ungenred(after, 200); ! batch.empty() && ! stopFlag; batch = db.ungenred(after, 200))
            {
                std::vector<std::pair<juce::int64, juce::String>> genres;
                for (const auto& [id, file] : batch)
                {
                    after = id;
                    if (stopFlag)
                        break;
                    if (file != juce::File() && file.existsAsFile())
                        genres.emplace_back(id, nuvo::analysis::readTextMetadata(file).genre);
                }
                db.setGenres(genres);
            }
            {
                std::scoped_lock lock(folderMutex);
                currentFolder.clear();
            }
            scanning = false;
            lastScan = std::chrono::steady_clock::now();
        }
        flushResults();
        std::unique_lock lock(queueMutex);
        scanCv.wait_for(lock, std::chrono::milliseconds(db.autoTagsStale() ? 20 : 250), [this] { return stopFlag.load() || rescanRequested.load(); });
    }
}

void Scanner::scanRoot(const Root& root, ScanReport& rep, std::vector<FoundFile>& found, std::set<juce::int64>& goneNow)
{
    {
        std::scoped_lock lock(folderMutex);
        currentFolder = root.folder.getFullPathName();
    }
    auto known = db.knownUnder(root.id);
    std::vector<juce::int64> present, reappeared;
    const auto& exts = nuvo::analysis::sampleExtensions();
    const auto rootRel = root.relPath == "." ? juce::String() : root.relPath;

    std::vector<std::function<void()>> pendingWrites;
    auto flushWrites = [&] {
        if (pendingWrites.empty())
            return;
        db.transaction([&] {
            for (auto& w : pendingWrites)
                w();
        });
        pendingWrites.clear();
    };

    for (const auto& entry : juce::RangedDirectoryIterator(root.folder, true, "*", juce::File::findFiles))
    {
        if (stopFlag)
            return;
        const auto file = entry.getFile();
        if (! exts.contains(file.getFileExtension().toLowerCase()) || entry.isHidden() || file.getFileName().startsWithChar('.'))
            continue;
        const auto relToRoot = file.getRelativePathFrom(root.folder).replaceCharacter('\\', '/');
        const auto rel = rootRel.isEmpty() ? relToRoot : rootRel + "/" + relToRoot;
        const auto size = entry.getFileSize();
        const auto mtime = entry.getModificationTime().toMilliseconds();
        const auto it = known.find(rel);
        ++rep.files;
        if (it != known.end())
        {
            present.push_back(it->second.id);
            if (it->second.status == SampleStatus::missing)
                reappeared.push_back(it->second.id);
            const bool changed = it->second.size != size || it->second.mtime != mtime;
            if (changed)
                ++rep.changed;
            if (changed)
                pendingWrites.push_back([this, id = root.id, vol = root.volumeId, rel, relToRoot, file, size, mtime] {
                    db.upsertFile(id, { vol, rel }, folderOf(relToRoot), file.getFileName(), size, mtime, true);
                });
            known.erase(it);
        }
        else
        {
            ++rep.added;
            pendingWrites.push_back([this, &found, id = root.id, vol = root.volumeId, rel, relToRoot, file, size, mtime] {
                const auto sampleId = db.upsertFile(id, { vol, rel }, folderOf(relToRoot), file.getFileName(), size, mtime, true);
                found.push_back({ sampleId, size, mtime, file.getFileName(), file });
            });
        }
        if (pendingWrites.size() >= 500)
            flushWrites();
    }
    flushWrites();

    std::vector<juce::int64> gone;
    for (const auto& [rel, k] : known)
        if (k.status != SampleStatus::missing)
            gone.push_back(k.id);
    rep.missing += static_cast<int>(gone.size());
    goneNow.insert(gone.begin(), gone.end());
    rep.reappeared += static_cast<int>(reappeared.size());
    if (! gone.empty())
        db.markMissing(gone);
    if (! reappeared.empty())
        db.markPresent(reappeared);
}

void Scanner::reconcileMoves(const std::vector<FoundFile>& found, const std::set<juce::int64>& goneNow, ScanReport& rep)
{
    if (found.empty())
        return;
    auto missing = db.missingBySize();
    if (missing.empty())
        return;
    std::set<juce::int64> taken;
    for (const auto& f : found)
    {
        if (stopFlag)
            return;
        const auto [first, last] = missing.equal_range(f.size);
        if (first == last)
            continue;
        juce::String hash;
        bool hashed = false;
        juce::int64 match = 0;
        int best = 0;
        for (auto it = first; it != last; ++it)
        {
            const auto& m = it->second;
            if (taken.count(m.id) != 0)
                continue;
            if (m.file != juce::File() && m.file.existsAsFile())
                continue; // it is there after all (back since the walk): this file is a copy, not a move
            int score = 0;
            if (m.hash.isNotEmpty())
            {
                if (! hashed)
                {
                    hash = fingerprint(f.file);
                    hashed = true;
                }
                if (hash.isNotEmpty() && hash == m.hash)
                    score = m.name == f.name ? 3 : 2;
            }
            else if (m.name == f.name && m.mtime == f.mtime)
                score = 1;
            if (score > best)
            {
                best = score;
                match = m.id;
            }
        }
        if (match != 0 && db.relocate(match, f.id))
        {
            taken.insert(match);
            ++rep.moved;
            --rep.added;
            if (goneNow.count(match) != 0)
                --rep.missing;
        }
    }
}

void Scanner::enqueuePending()
{
    const auto ids = db.pendingAnalysis();
    std::scoped_lock lock(queueMutex);
    for (auto id : ids)
        if (queuedIds.count(id) == 0 && inFlight.count(id) == 0)
        {
            queuedIds.insert(id);
            normal.push_back(id);
        }
    queueCv.notify_all();
}

// ---- Workers ---------------------------------------------------------------------------------------------------------
void Scanner::workerLoop()
{
    juce::Thread::setCurrentThreadName("NuvoCrate analysis");
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    while (! stopFlag)
    {
        juce::int64 id = 0;
        {
            std::unique_lock lock(queueMutex);
            queueCv.wait_for(lock, std::chrono::milliseconds(500), [this] { return stopFlag.load() || ! priority.empty() || ! normal.empty(); });
            if (stopFlag)
                return;
            auto& q = ! priority.empty() ? priority : normal;
            if (q.empty())
                continue;
            id = q.front();
            q.pop_front();
            queuedIds.erase(id);
            inFlight.insert(id);
        }

        LibraryDatabase::AnalysisResult result;
        result.id = id;
        const auto row = db.row(id);
        if (row && row->online && row->file.existsAsFile())
        {
            nuvo::analysis::AnalysisOptions options;
            options.tempoRangeLow = rangeLow.load();
            options.cancel = &stopFlag;
            auto decoded = nuvo::analysis::decodeSample(formats, row->file, options.maxSeconds);
            if (decoded.ok)
            {
                const auto rootFolder = db.root(row->rootId);
                juce::String folders = row->folder;
                result.info = nuvo::analysis::analyseSample(decoded.audio, decoded.sampleRate, row->file.getFileName(), folders,
                                                            decoded.meta, options);
                result.format = decoded.format;
            }
            else
            {
                result.info.error = decoded.error;
                result.info.hints = nuvo::analysis::parseHints(row->file.getFileName(), row->folder);
            }
            result.hash = fingerprint(row->file);
        }
        else
            result.info.error = "file not found";

        if (stopFlag && ! result.info.ok)
        {
            std::scoped_lock lock(queueMutex);
            inFlight.erase(id);
            return; // cancelled mid-way: analysed again next time
        }
        {
            std::scoped_lock lock(resultsMutex);
            results.push_back(std::move(result));
        }
        {
            std::scoped_lock lock(queueMutex);
            inFlight.erase(id);
        }
        ++analysed;
    }
}

void Scanner::flushResults()
{
    std::vector<LibraryDatabase::AnalysisResult> batch;
    {
        std::scoped_lock lock(resultsMutex);
        batch.swap(results);
    }
    db.storeAnalyses(batch);
}
} // namespace nuvocrate
