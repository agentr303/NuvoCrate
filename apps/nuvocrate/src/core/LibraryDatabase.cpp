#include "LibraryDatabase.h"

#include <algorithm>
#include <cmath>

#include <sqlite3.h>

#include <nuvo/analysis/EnergyScore.h>
#include <nuvo/analysis/rk/KeyTypes.h>

namespace nuvocrate
{
namespace
{
constexpr int schemaVersion = 7;

// RAII statement.
class Stmt
{
public:
    Stmt(sqlite3* db, const char* sql)
    {
        if (sqlite3_prepare_v2(db, sql, -1, &s, nullptr) != SQLITE_OK)
        {
            DBG("SQL prepare failed: " << sqlite3_errmsg(db) << "\n" << sql);
            s = nullptr;
        }
    }
    ~Stmt() { sqlite3_finalize(s); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;

    explicit operator bool() const { return s != nullptr; }
    sqlite3_stmt* get() const { return s; }
    Stmt& bind(int i, juce::int64 v) { sqlite3_bind_int64(s, i, v); return *this; }
    Stmt& bind(int i, int v) { sqlite3_bind_int(s, i, v); return *this; }
    Stmt& bind(int i, double v) { sqlite3_bind_double(s, i, v); return *this; }
    Stmt& bind(int i, const juce::String& v) { sqlite3_bind_text(s, i, v.toRawUTF8(), -1, SQLITE_TRANSIENT); return *this; }
    Stmt& bindBlob(int i, const void* data, int size) { sqlite3_bind_blob(s, i, data, size, SQLITE_TRANSIENT); return *this; }
    Stmt& bindNull(int i) { sqlite3_bind_null(s, i); return *this; }
    bool step() { return s != nullptr && sqlite3_step(s) == SQLITE_ROW; }
    bool run()
    {
        if (s == nullptr)
            return false;
        const int rc = sqlite3_step(s);
        sqlite3_reset(s);
        return rc == SQLITE_DONE || rc == SQLITE_ROW;
    }
    void reset() { sqlite3_reset(s); sqlite3_clear_bindings(s); }
    juce::int64 i64(int c) const { return sqlite3_column_int64(s, c); }
    int i32(int c) const { return sqlite3_column_int(s, c); }
    double f64(int c) const { return sqlite3_column_double(s, c); }
    bool isNull(int c) const { return sqlite3_column_type(s, c) == SQLITE_NULL; }
    juce::String text(int c) const
    {
        const auto* t = reinterpret_cast<const char*>(sqlite3_column_text(s, c));
        return t != nullptr ? juce::String(juce::CharPointer_UTF8(t)) : juce::String();
    }
    juce::MemoryBlock blob(int c) const
    {
        const void* d = sqlite3_column_blob(s, c);
        return d != nullptr ? juce::MemoryBlock(d, static_cast<std::size_t>(sqlite3_column_bytes(s, c))) : juce::MemoryBlock();
    }

private:
    sqlite3_stmt* s = nullptr;
};

juce::String toRel(const juce::String& path) { return path.replaceCharacter('\\', '/'); }

juce::int64 volumeSerialFor(const juce::File& root)
{
    const auto serial = static_cast<juce::int64>(static_cast<juce::uint32>(root.getVolumeSerialNumber()));
    if (serial != 0)
        return serial;
    // No serial (a network share): its path stands in, hashed (high bit set so it never meets a real serial).
    return static_cast<juce::int64>(root.getFullPathName().toLowerCase().hashCode64() | (juce::int64(1) << 62));
}

// The FTS text for a name: the name as it is and its tokens ("Bass_Rolling_124bpm" also as "Bass Rolling 124 bpm").
juce::String ftsName(const juce::String& name)
{
    const auto base = name.upToLastOccurrenceOf(".", false, false);
    return base + " " + nuvo::analysis::tokenise(base).joinIntoString(" ");
}

void effectiveFit(int key, const juce::String& camelot, int& num, int& minor)
{
    num = 0;
    minor = -1;
    if (camelot.isNotEmpty())
    {
        num = camelot.getIntValue();
        minor = camelot.endsWithIgnoreCase("A") ? 1 : 0;
    }
    else if (key >= 0)
    {
        const auto k = rk::toMusicalKey(key);
        num = k.camelotNumber();
        minor = k.minor ? 1 : 0;
    }
}
} // namespace

juce::String folderOf(const juce::String& relToRoot)
{
    return relToRoot.containsChar('/') ? relToRoot.upToLastOccurrenceOf("/", false, false) : juce::String();
}

// ---- Filter <-> JSON (smart collections) -----------------------------------------------------------------------------
juce::var Filter::toVar() const
{
    auto* o = new juce::DynamicObject();
    o->setProperty("text", text);
    o->setProperty("type", type);
    o->setProperty("bpmMin", bpmMin);
    o->setProperty("bpmMax", bpmMax);
    o->setProperty("key", key);
    o->setProperty("fitsSession", fitsSession);
    juce::Array<juce::var> b;
    for (int x : bars)
        b.add(x);
    o->setProperty("bars", b);
    o->setProperty("energyMin", energyMin);
    o->setProperty("energyMax", energyMax);
    o->setProperty("tags", tags.joinIntoString("\n"));
    o->setProperty("source", static_cast<int>(source));
    o->setProperty("sourceId", sourceId);
    o->setProperty("folderPrefix", folderPrefix);
    return juce::var(o);
}

Filter Filter::fromVar(const juce::var& v)
{
    Filter f;
    if (! v.isObject())
        return f;
    f.text = v.getProperty("text", {}).toString();
    f.type = v.getProperty("type", 0);
    f.bpmMin = v.getProperty("bpmMin", 0.0);
    f.bpmMax = v.getProperty("bpmMax", 0.0);
    f.key = v.getProperty("key", -1);
    f.fitsSession = v.getProperty("fitsSession", false);
    if (const auto* b = v.getProperty("bars", {}).getArray())
        for (const auto& x : *b)
            f.bars.insert(static_cast<int>(x));
    f.energyMin = v.getProperty("energyMin", 0);
    f.energyMax = v.getProperty("energyMax", 0);
    f.tags.addLines(v.getProperty("tags", {}).toString());
    f.tags.removeEmptyStrings();
    f.source = static_cast<Source>(static_cast<int>(v.getProperty("source", 0)));
    f.sourceId = static_cast<juce::int64>(v.getProperty("sourceId", 0));
    f.folderPrefix = v.getProperty("folderPrefix", {}).toString();
    return f;
}

// ---------------------------------------------------------------------------------------------------------------------
LibraryDatabase::LibraryDatabase() = default;
LibraryDatabase::~LibraryDatabase() { close(); }

bool LibraryDatabase::open(const juce::File& file)
{
    std::scoped_lock lock(mutex);
    close();
    file.getParentDirectory().createDirectory();
    if (sqlite3_open_v2(file.getFullPathName().toRawUTF8(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr)
        != SQLITE_OK)
    {
        close();
        return false;
    }
    sqlite3_busy_timeout(db, 5000);
    exec("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA foreign_keys=ON; PRAGMA temp_store=MEMORY; PRAGMA cache_size=-65536; PRAGMA mmap_size=268435456;");
    if (! migrate())
    {
        close();
        return false;
    }
    refreshVolumes();
    retagCursor = 0;
    retagPending = metaValue("tag_dictionary") != tagDictionary.fingerprint();
    refreshTagGroups(); // tags from before v7 get theirs
    bump();
    return true;
}

void LibraryDatabase::close()
{
    std::scoped_lock lock(mutex);
    if (db != nullptr)
        sqlite3_close_v2(db);
    db = nullptr;
}

juce::String LibraryDatabase::lastError() const
{
    std::scoped_lock lock(mutex);
    return db != nullptr ? juce::String(sqlite3_errmsg(db)) : juce::String("not open");
}

bool LibraryDatabase::exec(const char* sql)
{
    char* err = nullptr;
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &err);
    if (err != nullptr)
    {
        DBG("SQL: " << err);
        sqlite3_free(err);
    }
    return rc == SQLITE_OK;
}

bool LibraryDatabase::migrate()
{
    int version = 0;
    {
        Stmt s(db, "PRAGMA user_version");
        if (s.step())
            version = s.i32(0);
    }
    if (version >= schemaVersion)
        return true;
    if (version == 1)
    {
        // v2: the waveform, features and onsets move out of `samples`, which the browser scans on every keystroke.
        // (And v3's step, below.)
        if (! exec(R"SQL(
BEGIN;
CREATE TABLE sample_data(id INTEGER PRIMARY KEY REFERENCES samples(id) ON DELETE CASCADE, overview BLOB, features BLOB, onsets BLOB);
INSERT INTO sample_data(id, overview, features, onsets) SELECT id, overview, features, onsets FROM samples WHERE overview IS NOT NULL;
ALTER TABLE samples DROP COLUMN overview;
ALTER TABLE samples DROP COLUMN features;
ALTER TABLE samples DROP COLUMN onsets;
CREATE INDEX IF NOT EXISTS samples_name ON samples(name COLLATE NOCASE, status);
UPDATE samples SET hash=NULL;
PRAGMA user_version=3;
COMMIT;
)SQL"))
            return false;
        version = 3;
    }
    if (version == 2)
    {
        // v3: duplicates are found by a hash of the whole file (v2 hashed only its size, first and last 64 KB, so
        // different samples of one length with silent ends matched). The old hashes go; the scanner makes new ones.
        if (! exec("BEGIN; UPDATE samples SET hash=NULL; PRAGMA user_version=3; COMMIT;"))
            return false;
        version = 3;
    }
    if (version == 3)
    {
        // v4: the waveform's colour (where the sound sits, low to high). The scanner fills it in for samples already
        // analysed.
        if (! exec("BEGIN; ALTER TABLE sample_data ADD COLUMN tone BLOB; PRAGMA user_version=4; COMMIT;"))
            return false;
        version = 4;
    }
    if (version == 4)
    {
        // v5: a one-shot's two notes, when it is two (analysis version 5 fills them in).
        if (! exec("BEGIN; ALTER TABLE samples ADD COLUMN lower_midi REAL DEFAULT -1; ALTER TABLE samples ADD COLUMN upper_midi REAL DEFAULT -1;"
                   " PRAGMA user_version=5; COMMIT;"))
            return false;
        version = 5;
    }
    if (version == 5)
    {
        // v6: auto tags the user took off one sample (kept off when the names are read again), and small key/value
        // state (which tag dictionary the auto tags were last read with).
        if (! exec(R"SQL(
BEGIN;
CREATE TABLE IF NOT EXISTS hidden_tags(sample_id INTEGER NOT NULL REFERENCES samples(id) ON DELETE CASCADE,
    tag_id INTEGER NOT NULL REFERENCES tags(id) ON DELETE CASCADE, PRIMARY KEY(sample_id, tag_id));
CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY, value TEXT);
PRAGMA user_version=6;
COMMIT;
)SQL"))
            return false;
        version = 6;
    }
    if (version == 6)
    {
        // v7: the genre a file's own metadata gives (NULL: not read yet; the scanner reads it), and each tag's group.
        const auto hasColumn = [this](const char* table, const char* column) {
            Stmt q(db, (juce::String("SELECT 1 FROM pragma_table_info('") + table + "') WHERE name=?").toRawUTF8());
            q.bind(1, juce::String(column));
            return q.step();
        };
        juce::String sql("BEGIN;");
        if (! hasColumn("samples", "genre"))
            sql << " ALTER TABLE samples ADD COLUMN genre TEXT;";
        if (! hasColumn("tags", "grp"))
            sql << " ALTER TABLE tags ADD COLUMN grp TEXT NOT NULL DEFAULT '';";
        sql << " PRAGMA user_version=7; COMMIT;";
        return exec(sql.toRawUTF8());
    }
    const char* schema = R"SQL(
BEGIN;
CREATE TABLE IF NOT EXISTS volumes(id INTEGER PRIMARY KEY, serial INTEGER UNIQUE NOT NULL, label TEXT, last_root TEXT);
CREATE TABLE IF NOT EXISTS roots(id INTEGER PRIMARY KEY, volume_id INTEGER NOT NULL REFERENCES volumes(id),
    rel_path TEXT NOT NULL, name TEXT, added INTEGER, UNIQUE(volume_id, rel_path));
CREATE TABLE IF NOT EXISTS samples(
    id INTEGER PRIMARY KEY,
    volume_id INTEGER NOT NULL REFERENCES volumes(id),
    rel_path TEXT NOT NULL,
    root_id INTEGER REFERENCES roots(id) ON DELETE CASCADE,
    folder TEXT, name TEXT,
    size INTEGER, mtime INTEGER, hash TEXT, format TEXT, rate REAL, channels INTEGER, duration REAL,
    version INTEGER NOT NULL DEFAULT 0, status INTEGER NOT NULL DEFAULT 0, error TEXT,
    type INTEGER DEFAULT 0, kind INTEGER DEFAULT 0, perc REAL,
    bpm REAL DEFAULT 0, bpm_conf REAL, bpm_source TEXT, bars REAL DEFAULT 0, beat_one REAL DEFAULT 0,
    key INTEGER DEFAULT -1, key_name TEXT, camelot TEXT, key_conf REAL, key_source TEXT, tuning REAL,
    root_midi REAL DEFAULT -1, root_pc INTEGER DEFAULT -1, chord INTEGER DEFAULT -1, root_conf REAL,
    lower_midi REAL DEFAULT -1, upper_midi REAL DEFAULT -1,
    energy REAL DEFAULT 0,
    hint_bpm REAL DEFAULT 0, hint_key INTEGER DEFAULT -1, bpm_disagrees INTEGER DEFAULT 0, key_disagrees INTEGER DEFAULT 0,
    pinned_bpm REAL DEFAULT 0, pinned_key INTEGER DEFAULT -1, genre TEXT,
    fit_num INTEGER DEFAULT 0, fit_minor INTEGER DEFAULT -1,
    rating INTEGER NOT NULL DEFAULT 0, favourite INTEGER NOT NULL DEFAULT 0,
    added INTEGER, last_played INTEGER, play_count INTEGER NOT NULL DEFAULT 0, dragged INTEGER,
    UNIQUE(volume_id, rel_path));
CREATE TABLE IF NOT EXISTS sample_data(id INTEGER PRIMARY KEY REFERENCES samples(id) ON DELETE CASCADE,
    overview BLOB, features BLOB, onsets BLOB, tone BLOB);
CREATE INDEX IF NOT EXISTS samples_name ON samples(name COLLATE NOCASE, status);
CREATE INDEX IF NOT EXISTS samples_root ON samples(root_id, folder);
CREATE INDEX IF NOT EXISTS samples_status ON samples(status, version);
CREATE INDEX IF NOT EXISTS samples_bpm ON samples(bpm);
CREATE INDEX IF NOT EXISTS samples_hash ON samples(hash);
CREATE TABLE IF NOT EXISTS tags(id INTEGER PRIMARY KEY, name TEXT UNIQUE NOT NULL COLLATE NOCASE, grp TEXT NOT NULL DEFAULT '');
CREATE TABLE IF NOT EXISTS sample_tags(sample_id INTEGER NOT NULL REFERENCES samples(id) ON DELETE CASCADE,
    tag_id INTEGER NOT NULL REFERENCES tags(id) ON DELETE CASCADE, auto INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(sample_id, tag_id));
CREATE INDEX IF NOT EXISTS sample_tags_tag ON sample_tags(tag_id);
CREATE TABLE IF NOT EXISTS collections(id INTEGER PRIMARY KEY, name TEXT NOT NULL, colour INTEGER DEFAULT 0,
    smart_query TEXT, sort INTEGER DEFAULT 0);
CREATE TABLE IF NOT EXISTS collection_items(collection_id INTEGER NOT NULL REFERENCES collections(id) ON DELETE CASCADE,
    sample_id INTEGER NOT NULL REFERENCES samples(id) ON DELETE CASCADE, added INTEGER,
    PRIMARY KEY(collection_id, sample_id));
CREATE VIRTUAL TABLE IF NOT EXISTS samples_fts USING fts5(name, folder, tags, tokenize='unicode61 remove_diacritics 2', prefix='1 2 3');
CREATE TABLE IF NOT EXISTS hidden_tags(sample_id INTEGER NOT NULL REFERENCES samples(id) ON DELETE CASCADE,
    tag_id INTEGER NOT NULL REFERENCES tags(id) ON DELETE CASCADE, PRIMARY KEY(sample_id, tag_id));
CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY, value TEXT);
PRAGMA user_version=7;
COMMIT;
)SQL";
    return exec(schema);
}

// ---- Volumes ---------------------------------------------------------------------------------------------------------
void LibraryDatabase::refreshVolumes()
{
    std::scoped_lock lock(mutex);
    volumeRoots.clear();
    serialToVolume.clear();
    {
        Stmt s(db, "SELECT id, serial FROM volumes");
        while (s.step())
            serialToVolume[s.i64(1)] = s.i64(0);
    }
    juce::Array<juce::File> mounted;
    juce::File::findFileSystemRoots(mounted);
    for (const auto& root : mounted)
    {
        if (! root.isDirectory())
            continue;
        const auto serial = volumeSerialFor(root);
        if (const auto it = serialToVolume.find(serial); it != serialToVolume.end())
        {
            volumeRoots[it->second] = root;
            Stmt u(db, "UPDATE volumes SET last_root=? WHERE id=?");
            u.bind(1, root.getFullPathName()).bind(2, it->second).run();
        }
    }
    bump();
}

std::optional<LibraryDatabase::Location> LibraryDatabase::locate(const juce::File& file)
{
    std::scoped_lock lock(mutex);
    juce::Array<juce::File> mounted;
    juce::File::findFileSystemRoots(mounted);
    juce::File best;
    for (const auto& r : mounted)
        if ((file == r || file.isAChildOf(r)) && r.getFullPathName().length() > best.getFullPathName().length())
            best = r;
    if (best == juce::File())
        return {};
    const auto serial = volumeSerialFor(best);
    juce::int64 volumeId = 0;
    if (const auto it = serialToVolume.find(serial); it != serialToVolume.end())
        volumeId = it->second;
    else
    {
        Stmt s(db, "INSERT INTO volumes(serial, label, last_root) VALUES(?,?,?)");
        s.bind(1, serial).bind(2, best.getVolumeLabel()).bind(3, best.getFullPathName()).run();
        volumeId = sqlite3_last_insert_rowid(db);
        serialToVolume[serial] = volumeId;
    }
    volumeRoots[volumeId] = best;
    return Location { volumeId, toRel(file.getRelativePathFrom(best)) };
}

juce::File LibraryDatabase::resolve(juce::int64 volumeId, const juce::String& relPath) const
{
    std::scoped_lock lock(mutex);
    const auto it = volumeRoots.find(volumeId);
    if (it == volumeRoots.end())
        return {};
    return relPath.isEmpty() || relPath == "." ? it->second : it->second.getChildFile(relPath);
}

void LibraryDatabase::transaction(const std::function<void()>& fn)
{
    std::scoped_lock lock(mutex);
    const bool outer = sqlite3_get_autocommit(db) != 0;
    if (outer)
        exec("BEGIN");
    fn();
    if (outer)
        exec("COMMIT");
}

// ---- Roots -----------------------------------------------------------------------------------------------------------
juce::int64 LibraryDatabase::addRoot(const juce::File& folder)
{
    std::scoped_lock lock(mutex);
    const auto loc = locate(folder);
    if (! loc)
        return 0;
    {
        Stmt s(db, "INSERT OR IGNORE INTO roots(volume_id, rel_path, name, added) VALUES(?,?,?,?)");
        s.bind(1, loc->volumeId).bind(2, loc->relPath).bind(3, folder.getFileName().isEmpty() ? folder.getFullPathName() : folder.getFileName())
            .bind(4, juce::Time::currentTimeMillis()).run();
    }
    Stmt q(db, "SELECT id FROM roots WHERE volume_id=? AND rel_path=?");
    q.bind(1, loc->volumeId).bind(2, loc->relPath);
    bumpStructure();
    return q.step() ? q.i64(0) : 0;
}

void LibraryDatabase::removeRoot(juce::int64 id)
{
    std::scoped_lock lock(mutex);
    transaction([&] {
        Stmt f(db, "DELETE FROM samples_fts WHERE rowid IN (SELECT id FROM samples WHERE root_id=?)");
        f.bind(1, id).run();
        Stmt s(db, "DELETE FROM samples WHERE root_id=?");
        s.bind(1, id).run();
        Stmt r(db, "DELETE FROM roots WHERE id=?");
        r.bind(1, id).run();
    });
    bumpStructure();
}

std::vector<Root> LibraryDatabase::roots()
{
    std::scoped_lock lock(mutex);
    std::vector<Root> out;
    Stmt s(db, "SELECT r.id, r.volume_id, r.rel_path, r.name, (SELECT count(*) FROM samples WHERE root_id=r.id AND status<>3) "
               "FROM roots r ORDER BY r.name COLLATE NOCASE");
    while (s.step())
    {
        Root r;
        r.id = s.i64(0);
        r.volumeId = s.i64(1);
        r.relPath = s.text(2);
        r.folder = resolve(s.i64(1), s.text(2));
        r.online = r.folder != juce::File() && r.folder.isDirectory();
        r.name = s.text(3);
        r.count = s.i32(4);
        out.push_back(r);
    }
    return out;
}

std::optional<Root> LibraryDatabase::root(juce::int64 id)
{
    for (auto& r : roots())
        if (r.id == id)
            return r;
    return {};
}

std::vector<std::pair<juce::String, int>> LibraryDatabase::folderCounts(juce::int64 rootId)
{
    std::scoped_lock lock(mutex);
    std::vector<std::pair<juce::String, int>> out;
    Stmt s(db, "SELECT folder, count(*) FROM samples WHERE root_id=? AND status<>3 GROUP BY folder");
    s.bind(1, rootId);
    while (s.step())
        out.emplace_back(s.text(0), s.i32(1));
    return out;
}

// ---- Scanning --------------------------------------------------------------------------------------------------------
std::map<juce::String, LibraryDatabase::Known> LibraryDatabase::knownUnder(juce::int64 rootId)
{
    std::scoped_lock lock(mutex);
    std::map<juce::String, Known> out;
    Stmt s(db, "SELECT rel_path, id, size, mtime, version, status FROM samples WHERE root_id=?");
    s.bind(1, rootId);
    while (s.step())
        out[s.text(0)] = Known { s.i64(1), s.i64(2), s.i64(3), s.i32(4), static_cast<SampleStatus>(s.i32(5)) };
    return out;
}

juce::int64 LibraryDatabase::upsertFile(juce::int64 rootId, const Location& loc, const juce::String& folder, const juce::String& name,
                                        juce::int64 size, juce::int64 mtime, bool changed)
{
    std::scoped_lock lock(mutex);
    Stmt find(db, "SELECT id FROM samples WHERE volume_id=? AND rel_path=?");
    find.bind(1, loc.volumeId).bind(2, loc.relPath);
    juce::int64 id = 0;
    if (find.step())
    {
        id = find.i64(0);
        if (changed)
        {
            Stmt u(db, "UPDATE samples SET size=?, mtime=?, status=0, version=0, root_id=?, folder=?, name=?, genre=NULL WHERE id=?");
            u.bind(1, size).bind(2, mtime).bind(3, rootId).bind(4, folder).bind(5, name).bind(6, id).run();
            applyAutoTags(id);
            refreshFts(id);
        }
    }
    else
    {
        Stmt ins(db, "INSERT INTO samples(volume_id, rel_path, root_id, folder, name, size, mtime, added) VALUES(?,?,?,?,?,?,?,?)");
        ins.bind(1, loc.volumeId).bind(2, loc.relPath).bind(3, rootId).bind(4, folder).bind(5, name).bind(6, size).bind(7, mtime)
            .bind(8, juce::Time::currentTimeMillis()).run();
        id = sqlite3_last_insert_rowid(db);
        applyAutoTags(id); // searchable by tag at once, long before its analysis
        refreshFts(id);
    }
    bumpStructure();
    return id;
}

void LibraryDatabase::markMissing(const std::vector<juce::int64>& ids)
{
    std::scoped_lock lock(mutex);
    transaction([&] {
        Stmt s(db, "UPDATE samples SET status=3 WHERE id=?");
        for (auto id : ids)
        {
            s.bind(1, id);
            s.run();
        }
    });
    bumpStructure();
}

void LibraryDatabase::markPresent(const std::vector<juce::int64>& ids)
{
    std::scoped_lock lock(mutex);
    transaction([&] {
        Stmt s(db, "UPDATE samples SET status=CASE WHEN version>0 AND error IS NULL THEN 1 WHEN version>0 THEN 2 ELSE 0 END "
                   "WHERE id=? AND status=3");
        for (auto id : ids)
        {
            s.bind(1, id);
            s.run();
        }
    });
    bumpStructure();
}

std::multimap<juce::int64, LibraryDatabase::MissingFile> LibraryDatabase::missingBySize()
{
    std::scoped_lock lock(mutex);
    std::multimap<juce::int64, MissingFile> out;
    Stmt s(db, "SELECT id, size, mtime, name, hash, volume_id, rel_path FROM samples WHERE status=3");
    while (s.step())
    {
        MissingFile m;
        m.id = s.i64(0);
        m.size = s.i64(1);
        m.mtime = s.i64(2);
        m.name = s.text(3);
        m.hash = s.text(4);
        m.file = resolve(s.i64(5), s.text(6));
        out.emplace(m.size, m);
    }
    return out;
}

namespace
{
bool sameHints(const nuvo::analysis::SampleHints& a, const nuvo::analysis::SampleHints& b)
{
    const bool sameKey = a.key.has_value() == b.key.has_value()
                         && (! a.key || (a.key->tonic == b.key->tonic && a.key->minor == b.key->minor && a.key->explicitMode == b.key->explicitMode));
    return a.bpm == b.bpm && a.bpmMarked == b.bpmMarked && a.bars == b.bars && a.type == b.type && sameKey && a.tags == b.tags;
}
} // namespace

bool LibraryDatabase::relocate(juce::int64 oldId, juce::int64 newId)
{
    std::scoped_lock lock(mutex);
    if (oldId == newId)
        return false;
    juce::int64 volumeId = 0, rootId = 0, size = 0, mtime = 0;
    juce::String relPath, folder, name;
    {
        Stmt q(db, "SELECT volume_id, rel_path, root_id, folder, name, size, mtime FROM samples WHERE id=? AND version=0 AND status=0");
        q.bind(1, newId);
        if (! q.step())
            return false;
        volumeId = q.i64(0);
        relPath = q.text(1);
        rootId = q.i64(2);
        folder = q.text(3);
        name = q.text(4);
        size = q.i64(5);
        mtime = q.i64(6);
    }
    juce::String oldFolder, oldName;
    {
        Stmt q(db, "SELECT folder, name FROM samples WHERE id=? AND status=3");
        q.bind(1, oldId);
        if (! q.step())
            return false;
        oldFolder = q.text(0);
        oldName = q.text(1);
    }
    const bool reread = ! sameHints(nuvo::analysis::parseHints(oldName, oldFolder), nuvo::analysis::parseHints(name, folder));
    bool ok = true;
    transaction([&] {
        Stmt f(db, "DELETE FROM samples_fts WHERE rowid=?");
        f.bind(1, newId).run();
        Stmt d(db, "DELETE FROM samples WHERE id=?");
        ok = d.bind(1, newId).run();
        if (! ok)
            return;
        Stmt u(db, reread ? "UPDATE samples SET volume_id=?, rel_path=?, root_id=?, folder=?, name=?, size=?, mtime=?, status=0, version=0 WHERE id=?"
                          : "UPDATE samples SET volume_id=?, rel_path=?, root_id=?, folder=?, name=?, size=?, mtime=?, "
                            "status=CASE WHEN version>0 AND error IS NULL THEN 1 WHEN version>0 THEN 2 ELSE 0 END WHERE id=?");
        ok = u.bind(1, volumeId).bind(2, relPath).bind(3, rootId).bind(4, folder).bind(5, name).bind(6, size).bind(7, mtime).bind(8, oldId).run();
        applyAutoTags(oldId);
        refreshFts(oldId);
    });
    bumpStructure();
    return ok;
}

void LibraryDatabase::requestReanalysis(juce::int64 id)
{
    std::scoped_lock lock(mutex);
    Stmt s(db, "UPDATE samples SET version=0, status=CASE WHEN status=3 THEN 3 ELSE 0 END WHERE id=?");
    s.bind(1, id).run();
    bump();
}

std::vector<std::pair<juce::int64, juce::File>> LibraryDatabase::unhashed(juce::int64 afterId, int limit)
{
    std::scoped_lock lock(mutex);
    std::vector<std::pair<juce::int64, juce::File>> out;
    Stmt s(db, "SELECT id, volume_id, rel_path FROM samples WHERE hash IS NULL AND status=1 AND id>? ORDER BY id LIMIT ?");
    s.bind(1, afterId).bind(2, limit);
    while (s.step())
        out.emplace_back(s.i64(0), resolve(s.i64(1), s.text(2)));
    return out;
}

std::vector<std::pair<juce::int64, juce::File>> LibraryDatabase::untoned(juce::int64 afterId, int limit)
{
    std::scoped_lock lock(mutex);
    std::vector<std::pair<juce::int64, juce::File>> out;
    Stmt s(db, "SELECT s.id, s.volume_id, s.rel_path FROM samples s JOIN sample_data d ON d.id=s.id "
               "WHERE d.tone IS NULL AND s.status=1 AND s.id>? ORDER BY s.id LIMIT ?");
    s.bind(1, afterId).bind(2, limit);
    while (s.step())
        out.emplace_back(s.i64(0), resolve(s.i64(1), s.text(2)));
    return out;
}

void LibraryDatabase::setTones(const std::vector<std::pair<juce::int64, std::array<std::uint8_t, 256>>>& tones)
{
    if (tones.empty())
        return;
    std::scoped_lock lock(mutex);
    transaction([&] {
        Stmt s(db, "UPDATE sample_data SET tone=? WHERE id=?");
        for (const auto& [id, t] : tones)
        {
            s.bindBlob(1, t.data(), static_cast<int>(t.size())); // all zero for a file that can't be read now
            s.bind(2, id);
            s.run();
            s.reset();
        }
    });
    bump();
}

void LibraryDatabase::setHashes(const std::vector<std::pair<juce::int64, juce::String>>& hashes)
{
    if (hashes.empty())
        return;
    std::scoped_lock lock(mutex);
    transaction([&] {
        Stmt s(db, "UPDATE samples SET hash=? WHERE id=?");
        for (const auto& [id, h] : hashes)
        {
            if (h.isEmpty())
                s.bind(1, juce::String("-")); // unreadable now: not a duplicate of anything, not tried again each scan
            else
                s.bind(1, h);
            s.bind(2, id);
            s.run();
            s.reset();
        }
    });
    bump();
}

std::vector<juce::int64> LibraryDatabase::pendingAnalysis(int limit)
{
    std::scoped_lock lock(mutex);
    std::vector<juce::int64> out;
    Stmt s(db, "SELECT s.id FROM samples s JOIN roots r ON r.id=s.root_id WHERE s.status<>3 AND s.version<? "
               "ORDER BY r.added DESC, s.folder, s.name LIMIT ?");
    s.bind(1, nuvo::analysis::analysisVersion).bind(2, limit);
    while (s.step())
        out.push_back(s.i64(0));
    return out;
}

void LibraryDatabase::storeAnalyses(const std::vector<AnalysisResult>& results)
{
    if (results.empty())
        return;
    std::scoped_lock lock(mutex);
    const bool outer = sqlite3_get_autocommit(db) != 0;
    if (outer)
        exec("BEGIN");
    Stmt s(db, R"SQL(UPDATE samples SET
        version=?, status=?, error=?, format=?, rate=?, channels=?, duration=?, hash=?,
        type=?, kind=?, perc=?, bpm=?, bpm_conf=?, bpm_source=?, bars=?, beat_one=?,
        key=?, key_name=?, camelot=?, key_conf=?, key_source=?, tuning=?,
        root_midi=?, root_pc=?, chord=?, root_conf=?, lower_midi=?, upper_midi=?, energy=?,
        hint_bpm=?, hint_key=?, bpm_disagrees=?, key_disagrees=?,
        fit_num=CASE WHEN pinned_key>=0 THEN fit_num ELSE ? END, fit_minor=CASE WHEN pinned_key>=0 THEN fit_minor ELSE ? END
        WHERE id=?)SQL");
    Stmt blobs(db, "INSERT OR REPLACE INTO sample_data(id, overview, features, onsets, tone) VALUES(?,?,?,?,?)");
    for (const auto& r : results)
    {
        const auto& i = r.info;
        int fitNum = 0, fitMinor = -1;
        effectiveFit(i.key, i.camelot, fitNum, fitMinor);
        int p = 1;
        s.bind(p++, nuvo::analysis::analysisVersion);
        s.bind(p++, i.ok ? 1 : 2);
        if (i.ok && i.error.isEmpty())
            s.bindNull(p++);
        else
            s.bind(p++, i.error);
        s.bind(p++, r.format).bind(p++, i.sampleRate).bind(p++, i.channels).bind(p++, i.durationSeconds);
        if (r.hash.isEmpty())
            s.bindNull(p++);
        else
            s.bind(p++, r.hash);
        s.bind(p++, static_cast<int>(i.type)).bind(p++, static_cast<int>(i.kind)).bind(p++, i.percussiveness);
        s.bind(p++, i.bpm).bind(p++, i.bpmConfidence).bind(p++, i.bpmSource).bind(p++, i.bars).bind(p++, i.beatOneSeconds);
        s.bind(p++, i.key).bind(p++, i.keyName).bind(p++, i.camelot).bind(p++, i.keyConfidence).bind(p++, i.keySource).bind(p++, i.tuningCents);
        s.bind(p++, i.rootMidi).bind(p++, i.rootMidi >= 0.0 ? static_cast<int>(std::lround(i.rootMidi)) % 12 : -1);
        s.bind(p++, i.chord).bind(p++, i.rootConfidence).bind(p++, i.lowerMidi).bind(p++, i.upperMidi).bind(p++, i.energyRaw);
        const bool nameKey = i.hints.key && (i.hints.key->explicitMode || i.type == nuvo::analysis::SampleType::oneShot); // a bare note names a one-shot's root
        s.bind(p++, i.hints.bpm).bind(p++, nameKey ? rk::keyIndex(i.hints.key->tonic, i.hints.key->minor) : -1);
        s.bind(p++, i.bpmDisagrees ? 1 : 0).bind(p++, i.keyDisagrees ? 1 : 0);
        s.bind(p++, fitNum).bind(p++, fitMinor);
        s.bind(p++, r.id);
        s.run();
        s.reset();
        std::vector<float> onsets;
        for (double o : i.onsetsSeconds)
            onsets.push_back(static_cast<float>(o));
        blobs.bind(1, r.id);
        blobs.bindBlob(2, i.overview.data(), static_cast<int>(i.overview.size()));
        blobs.bindBlob(3, i.features.data(), static_cast<int>(i.features.size() * sizeof(float)));
        blobs.bindBlob(4, onsets.data(), static_cast<int>(onsets.size() * sizeof(float)));
        blobs.bindBlob(5, i.tone.data(), static_cast<int>(i.tone.size()));
        blobs.run();
        blobs.reset();
        refreshFts(r.id); // the key's name and code are searchable (the tags were read when the file was scanned)
    }
    if (outer)
        exec("COMMIT");
    bump();
}

// ---- Tags ------------------------------------------------------------------------------------------------------------
juce::int64 LibraryDatabase::tagId(const juce::String& tag, const juce::String& groupHint)
{
    auto group = tagDictionary.groupFor(tag);
    if (group.isEmpty())
        group = groupHint.isNotEmpty() ? groupHint : juce::String("other");
    Stmt ins(db, "INSERT OR IGNORE INTO tags(name, grp) VALUES(?,?)");
    ins.bind(1, tag).bind(2, group).run();
    Stmt q(db, "SELECT id FROM tags WHERE name=?");
    q.bind(1, tag);
    return q.step() ? q.i64(0) : 0;
}

bool LibraryDatabase::applyAutoTags(juce::int64 sample)
{
    Stmt q(db, "SELECT folder, name, genre FROM samples WHERE id=?");
    q.bind(1, sample);
    return q.step() && applyAutoTags(sample, q.text(0), q.text(1), q.text(2));
}

bool LibraryDatabase::applyAutoTags(juce::int64 sample, const juce::String& folder, const juce::String& name, const juce::String& genre)
{
    juce::StringArray current, user, hidden;
    {
        Stmt q(db, "SELECT t.name, st.auto FROM sample_tags st JOIN tags t ON t.id=st.tag_id WHERE st.sample_id=?");
        q.bind(1, sample);
        while (q.step())
            (q.i32(1) != 0 ? current : user).add(q.text(0));
        Stmt h(db, "SELECT t.name FROM hidden_tags h JOIN tags t ON t.id=h.tag_id WHERE h.sample_id=?");
        h.bind(1, sample);
        while (h.step())
            hidden.add(h.text(0));
    }
    juce::StringArray want, genres = tagDictionary.genreTags(genre);
    for (const auto& t : tagDictionary.tagsFor(name, folder))
        if (! hidden.contains(t, true) && ! user.contains(t, true))
            want.addIfNotAlreadyThere(t, true);
    for (const auto& t : genres)
        if (! hidden.contains(t, true) && ! user.contains(t, true))
            want.addIfNotAlreadyThere(t, true);
    const auto key = [](juce::StringArray a) {
        for (auto& t : a)
            t = t.toLowerCase();
        a.sort(false);
        return a.joinIntoString("\n");
    };
    if (key(want) == key(current))
        return false;
    Stmt del(db, "DELETE FROM sample_tags WHERE sample_id=? AND auto=1");
    del.bind(1, sample).run();
    Stmt ins(db, "INSERT OR IGNORE INTO sample_tags(sample_id, tag_id, auto) VALUES(?,?,1)");
    for (const auto& t : want)
    {
        ins.bind(1, sample).bind(2, tagId(t, genres.contains(t, true) ? "genre" : juce::String()));
        ins.run();
        ins.reset();
    }
    return true;
}

void LibraryDatabase::refreshTagGroups()
{
    // The dictionary's group wins; where it has none, a tag keeps "genre" (it came from a file's genre) or is "other".
    std::vector<std::pair<juce::int64, juce::String>> updates;
    {
        Stmt q(db, "SELECT id, name, grp FROM tags");
        while (q.step())
        {
            auto group = tagDictionary.groupFor(q.text(1));
            if (group.isEmpty())
                group = q.text(2) == "genre" ? juce::String("genre") : juce::String("other");
            if (group != q.text(2))
                updates.emplace_back(q.i64(0), group);
        }
    }
    Stmt u(db, "UPDATE tags SET grp=? WHERE id=?");
    for (const auto& [id, group] : updates)
    {
        u.bind(1, group).bind(2, id);
        u.run();
        u.reset();
    }
    if (! updates.empty())
        bump();
}

juce::String LibraryDatabase::tagGroup(const juce::String& tag)
{
    std::scoped_lock lock(mutex);
    Stmt q(db, "SELECT grp FROM tags WHERE name=?");
    q.bind(1, tag);
    if (q.step() && q.text(0).isNotEmpty())
        return q.text(0);
    const auto g = tagDictionary.groupFor(tag);
    return g.isNotEmpty() ? g : juce::String("other");
}

std::vector<std::pair<juce::int64, juce::File>> LibraryDatabase::ungenred(juce::int64 afterId, int limit)
{
    std::scoped_lock lock(mutex);
    std::vector<std::pair<juce::int64, juce::File>> out;
    Stmt s(db, "SELECT id, volume_id, rel_path FROM samples WHERE genre IS NULL AND status<>3 AND id>? ORDER BY id LIMIT ?");
    s.bind(1, afterId).bind(2, limit);
    while (s.step())
        out.emplace_back(s.i64(0), resolve(s.i64(1), s.text(2)));
    return out;
}

void LibraryDatabase::setGenres(const std::vector<std::pair<juce::int64, juce::String>>& genres)
{
    std::scoped_lock lock(mutex);
    if (genres.empty())
        return;
    bool changed = false;
    transaction([&] {
        Stmt u(db, "UPDATE samples SET genre=? WHERE id=?");
        for (const auto& [id, genre] : genres)
        {
            u.bind(1, genre).bind(2, id);
            u.run();
            u.reset();
            if (genre.isNotEmpty() && applyAutoTags(id))
            {
                refreshFts(id);
                changed = true;
            }
        }
    });
    if (changed)
        bump();
}

juce::String LibraryDatabase::metaValue(const juce::String& key)
{
    Stmt q(db, "SELECT value FROM meta WHERE key=?");
    q.bind(1, key);
    return q.step() ? q.text(0) : juce::String();
}

void LibraryDatabase::setMetaValue(const juce::String& key, const juce::String& value)
{
    Stmt u(db, "INSERT INTO meta(key, value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value");
    u.bind(1, key).bind(2, value).run();
}

void LibraryDatabase::setTagDictionary(const nuvo::analysis::TagDictionary& dictionary)
{
    std::scoped_lock lock(mutex);
    tagDictionary = dictionary;
    if (db == nullptr)
        return;
    refreshTagGroups();
    if (retagPending.load() || metaValue("tag_dictionary") != tagDictionary.fingerprint())
    {
        retagCursor = 0;
        retagPending = true;
    }
}

bool LibraryDatabase::retagSome(int batch)
{
    std::scoped_lock lock(mutex);
    if (db == nullptr || ! retagPending.load())
        return false;
    struct Item
    {
        juce::int64 id;
        juce::String folder, name, genre;
    };
    std::vector<Item> items;
    {
        Stmt q(db, "SELECT id, folder, name, genre FROM samples WHERE id>? ORDER BY id LIMIT ?");
        q.bind(1, retagCursor).bind(2, batch);
        while (q.step())
            items.push_back({ q.i64(0), q.text(1), q.text(2), q.text(3) });
    }
    if (items.empty())
    {
        setMetaValue("tag_dictionary", tagDictionary.fingerprint());
        retagPending = false;
        bump();
        return false;
    }
    bool any = false;
    transaction([&] {
        for (const auto& it : items)
        {
            if (applyAutoTags(it.id, it.folder, it.name, it.genre))
            {
                refreshFts(it.id);
                any = true;
            }
            retagCursor = it.id;
        }
    });
    if (any)
        bump();
    return true;
}

void LibraryDatabase::retagAll()
{
    while (retagSome(2000))
    {
    }
}

void LibraryDatabase::refreshFts(juce::int64 sample)
{
    Stmt del(db, "DELETE FROM samples_fts WHERE rowid=?");
    del.bind(1, sample).run();
    Stmt q(db, "SELECT s.name, s.folder, (SELECT group_concat(t.name, ' ') FROM sample_tags st JOIN tags t ON t.id=st.tag_id "
               "WHERE st.sample_id=s.id), s.key_name, s.camelot FROM samples s WHERE s.id=?");
    q.bind(1, sample);
    if (! q.step())
        return;
    Stmt ins(db, "INSERT INTO samples_fts(rowid, name, folder, tags) VALUES(?,?,?,?)");
    ins.bind(1, sample).bind(2, ftsName(q.text(0)))
        .bind(3, q.text(1).replaceCharacter('/', ' '))
        .bind(4, q.text(2) + " " + q.text(3) + " " + q.text(4))
        .run();
}

void LibraryDatabase::addTag(juce::int64 id, const juce::String& tag)
{
    std::scoped_lock lock(mutex);
    if (tag.trim().isEmpty())
        return;
    Stmt ins(db, "INSERT INTO sample_tags(sample_id, tag_id, auto) VALUES(?,?,0) ON CONFLICT(sample_id, tag_id) DO UPDATE SET auto=0");
    ins.bind(1, id).bind(2, tagId(tag.trim())).run();
    refreshFts(id);
    bump();
}

void LibraryDatabase::removeTag(juce::int64 id, const juce::String& tag)
{
    std::scoped_lock lock(mutex);
    Stmt del(db, "DELETE FROM sample_tags WHERE sample_id=? AND tag_id=(SELECT id FROM tags WHERE name=?)");
    del.bind(1, id).bind(2, tag).run();
    applyAutoTags(id); // the names may give it: it stays as an auto tag
    refreshFts(id);
    bump();
}

void LibraryDatabase::hideTag(juce::int64 id, const juce::String& tag)
{
    std::scoped_lock lock(mutex);
    if (tag.trim().isEmpty())
        return;
    const auto t = tagId(tag.trim());
    Stmt ins(db, "INSERT OR IGNORE INTO hidden_tags(sample_id, tag_id) VALUES(?,?)");
    ins.bind(1, id).bind(2, t).run();
    Stmt del(db, "DELETE FROM sample_tags WHERE sample_id=? AND tag_id=? AND auto=1");
    del.bind(1, id).bind(2, t).run();
    refreshFts(id);
    bump();
}

void LibraryDatabase::unhideTag(juce::int64 id, const juce::String& tag)
{
    std::scoped_lock lock(mutex);
    Stmt del(db, "DELETE FROM hidden_tags WHERE sample_id=? AND tag_id=(SELECT id FROM tags WHERE name=?)");
    del.bind(1, id).bind(2, tag).run();
    applyAutoTags(id);
    refreshFts(id);
    bump();
}

int LibraryDatabase::tagUseCount(const juce::String& tag)
{
    std::scoped_lock lock(mutex);
    Stmt q(db, "SELECT count(*) FROM sample_tags st JOIN tags t ON t.id=st.tag_id WHERE t.name=?");
    q.bind(1, tag);
    return q.step() ? q.i32(0) : 0;
}

void LibraryDatabase::rewriteSmartTags(const juce::String& from, const juce::String& to)
{
    std::vector<std::pair<juce::int64, juce::String>> changed;
    {
        Stmt q(db, "SELECT id, smart_query FROM collections WHERE smart_query IS NOT NULL AND smart_query<>''");
        while (q.step())
        {
            auto f = Filter::fromVar(juce::JSON::parse(q.text(1)));
            juce::StringArray tags;
            bool hit = false;
            for (const auto& t : f.tags)
            {
                if (t.equalsIgnoreCase(from))
                {
                    hit = true;
                    if (to.isNotEmpty())
                        tags.addIfNotAlreadyThere(to, true);
                }
                else
                    tags.addIfNotAlreadyThere(t, true);
            }
            if (! hit)
                continue;
            f.tags = tags;
            changed.emplace_back(q.i64(0), juce::JSON::toString(f.toVar(), true));
        }
    }
    Stmt u(db, "UPDATE collections SET smart_query=? WHERE id=?");
    for (const auto& [id, json] : changed)
    {
        u.bind(1, json).bind(2, id);
        u.run();
        u.reset();
    }
}

void LibraryDatabase::renameTag(const juce::String& fromName, const juce::String& toName)
{
    std::scoped_lock lock(mutex);
    const auto from = fromName.trim(), to = toName.trim();
    if (from.isEmpty() || to.isEmpty() || from == to)
        return;
    juce::int64 fromId = 0;
    {
        Stmt q(db, "SELECT id FROM tags WHERE name=?");
        q.bind(1, from);
        if (q.step())
            fromId = q.i64(0);
    }
    transaction([&] {
        if (fromId != 0 && from.equalsIgnoreCase(to))
        {
            Stmt u(db, "UPDATE tags SET name=? WHERE id=?"); // the same tag, written another way
            u.bind(1, to).bind(2, fromId).run();
        }
        else if (fromId != 0)
        {
            const auto toId = tagId(to);
            std::vector<juce::int64> affected;
            {
                Stmt q(db, "SELECT sample_id FROM sample_tags WHERE tag_id=?");
                q.bind(1, fromId);
                while (q.step())
                    affected.push_back(q.i64(0));
            }
            // A user tag wins over an auto tag where a sample has both.
            Stmt mv(db, "INSERT INTO sample_tags(sample_id, tag_id, auto) SELECT sample_id, ?, auto FROM sample_tags WHERE tag_id=? "
                        "ON CONFLICT(sample_id, tag_id) DO UPDATE SET auto=min(auto, excluded.auto)");
            mv.bind(1, toId).bind(2, fromId).run();
            Stmt mh(db, "INSERT OR IGNORE INTO hidden_tags(sample_id, tag_id) SELECT sample_id, ? FROM hidden_tags WHERE tag_id=?");
            mh.bind(1, toId).bind(2, fromId).run();
            Stmt d1(db, "DELETE FROM sample_tags WHERE tag_id=?");
            d1.bind(1, fromId).run();
            Stmt d2(db, "DELETE FROM hidden_tags WHERE tag_id=?");
            d2.bind(1, fromId).run();
            Stmt d3(db, "DELETE FROM tags WHERE id=?");
            d3.bind(1, fromId).run();
            for (auto id : affected)
                refreshFts(id);
        }
        rewriteSmartTags(from, to);
    });
    bump();
}

void LibraryDatabase::deleteTag(const juce::String& tagName)
{
    std::scoped_lock lock(mutex);
    const auto tag = tagName.trim();
    if (tag.isEmpty())
        return;
    transaction([&] {
        std::vector<juce::int64> affected;
        {
            Stmt q(db, "SELECT st.sample_id FROM sample_tags st JOIN tags t ON t.id=st.tag_id WHERE t.name=?");
            q.bind(1, tag);
            while (q.step())
                affected.push_back(q.i64(0));
        }
        Stmt d(db, "DELETE FROM tags WHERE name=?"); // sample_tags and hidden_tags rows go with it (ON DELETE CASCADE)
        d.bind(1, tag).run();
        for (auto id : affected)
            refreshFts(id);
        rewriteSmartTags(tag, {});
    });
    bump();
}

juce::StringArray LibraryDatabase::allTags(int limit, const juce::String& group)
{
    std::scoped_lock lock(mutex);
    juce::StringArray out;
    Stmt s(db, "SELECT t.name, count(*) c FROM tags t JOIN sample_tags st ON st.tag_id=t.id WHERE (?='' OR t.grp=?) "
               "GROUP BY t.id ORDER BY c DESC, t.name LIMIT ?");
    s.bind(1, group).bind(2, group).bind(3, limit);
    while (s.step())
        out.add(s.text(0));
    return out;
}

// ---- Browsing --------------------------------------------------------------------------------------------------------
static const char* rowColumns =
    "s.id, s.name, s.folder, s.volume_id, s.rel_path, s.status, s.type, s.kind, "
    "CASE WHEN s.pinned_bpm>0 THEN s.pinned_bpm ELSE s.bpm END, s.bars, s.duration, "
    "CASE WHEN s.pinned_key>=0 THEN s.pinned_key ELSE s.key END, s.key_name, s.camelot, s.root_midi, s.chord, s.energy, s.perc, "
    "s.rating, s.favourite, s.bpm_disagrees, s.key_disagrees, s.hint_bpm, s.hint_key, s.root_id, s.pinned_key, s.root_conf, "
    "s.lower_midi, s.upper_midi, (SELECT group_concat(t.name, ', ') FROM sample_tags st JOIN tags t ON t.id=st.tag_id WHERE st.sample_id=s.id)";

SampleRow LibraryDatabase::readRow(sqlite3_stmt* raw) const
{
    const auto text = [raw](int c) {
        const auto* t = reinterpret_cast<const char*>(sqlite3_column_text(raw, c));
        return t != nullptr ? juce::String(juce::CharPointer_UTF8(t)) : juce::String();
    };
    SampleRow r;
    r.id = sqlite3_column_int64(raw, 0);
    r.name = text(1);
    r.folder = text(2);
    r.file = resolve(sqlite3_column_int64(raw, 3), text(4));
    r.online = r.file != juce::File();
    r.status = static_cast<SampleStatus>(sqlite3_column_int(raw, 5));
    r.type = sqlite3_column_int(raw, 6);
    r.kind = sqlite3_column_int(raw, 7);
    r.bpm = sqlite3_column_double(raw, 8);
    r.bars = sqlite3_column_double(raw, 9);
    r.duration = sqlite3_column_double(raw, 10);
    r.key = sqlite3_column_int(raw, 11);
    r.keyName = text(12);
    r.camelot = text(13);
    r.rootMidi = sqlite3_column_double(raw, 14);
    r.chord = sqlite3_column_int(raw, 15);
    r.energyRaw = sqlite3_column_double(raw, 16);
    r.percussiveness = sqlite3_column_double(raw, 17);
    r.rating = sqlite3_column_int(raw, 18);
    r.favourite = sqlite3_column_int(raw, 19) != 0;
    r.bpmDisagrees = sqlite3_column_int(raw, 20) != 0;
    r.keyDisagrees = sqlite3_column_int(raw, 21) != 0;
    r.hintBpm = sqlite3_column_double(raw, 22);
    r.hintKey = sqlite3_column_int(raw, 23);
    r.rootId = sqlite3_column_int64(raw, 24);
    if (sqlite3_column_int(raw, 25) >= 0) // a pinned key replaces the analysis's name
    {
        r.keyName = rk::keyLongName(r.key);
        r.camelot = rk::camelotCode(r.key);
    }
    r.rootConfidence = sqlite3_column_double(raw, 26);
    r.lowerMidi = sqlite3_column_type(raw, 27) == SQLITE_NULL ? -1.0 : sqlite3_column_double(raw, 27);
    r.upperMidi = sqlite3_column_type(raw, 28) == SQLITE_NULL ? -1.0 : sqlite3_column_double(raw, 28);
    r.tags = text(29);
    return r;
}

namespace
{
// A smart collection's saved filter, narrowed by what the find bar adds now.
Filter mergeSmart(const Filter& saved, const Filter& now)
{
    Filter f = saved;
    if (saved.source == Filter::Source::collection)
        f.source = Filter::Source::all; // never a collection inside itself
    f.text = (saved.text + " " + now.text).trim();
    if (now.type != 0)
        f.type = now.type;
    if (now.bpmMin > 0.0)
        f.bpmMin = std::max(f.bpmMin, now.bpmMin);
    if (now.bpmMax > 0.0)
        f.bpmMax = f.bpmMax > 0.0 ? std::min(f.bpmMax, now.bpmMax) : now.bpmMax;
    if (now.key >= 0)
        f.key = now.key;
    f.fitsSession = saved.fitsSession || now.fitsSession;
    f.sessionKey = now.sessionKey;
    if (! now.bars.empty())
        f.bars = now.bars;
    if (now.energyMin > 1)
        f.energyMin = std::max(f.energyMin, now.energyMin);
    if (now.energyMax > 0)
        f.energyMax = f.energyMax > 0 ? std::min(f.energyMax, now.energyMax) : now.energyMax;
    for (const auto& t : now.tags)
        f.tags.addIfNotAlreadyThere(t);
    f.sortColumn = now.sortColumn;
    f.sortAscending = now.sortAscending;
    f.limit = now.limit;
    return f;
}
} // namespace

std::vector<SampleRow> LibraryDatabase::query(const Filter& f)
{
    std::scoped_lock lock(mutex);
    return select(f, nullptr);
}

std::vector<juce::int64> LibraryDatabase::queryIds(const Filter& f)
{
    std::scoped_lock lock(mutex);
    std::vector<juce::int64> ids;
    select(f, &ids);
    return ids;
}

std::vector<SampleRow> LibraryDatabase::rows(const std::vector<juce::int64>& ids)
{
    std::scoped_lock lock(mutex);
    std::vector<SampleRow> out;
    if (ids.empty())
        return out;
    juce::String list;
    for (std::size_t i = 0; i < ids.size(); ++i)
        list << (i > 0 ? "," : "") << juce::String(ids[i]);
    juce::String sql;
    sql << "SELECT " << rowColumns << " FROM samples s WHERE s.id IN (" << list << ")";
    Stmt s(db, sql.toRawUTF8());
    std::unordered_map<juce::int64, SampleRow> byId;
    while (s.step())
    {
        auto r = readRow(s.get());
        byId.emplace(r.id, std::move(r));
    }
    out.reserve(ids.size());
    for (const auto id : ids)
        if (auto it = byId.find(id); it != byId.end())
            out.push_back(std::move(it->second));
    return out;
}

std::vector<SampleRow> LibraryDatabase::select(const Filter& f, std::vector<juce::int64>* ids)
{
    if (f.source == Filter::Source::collection)
    {
        Stmt sq(db, "SELECT smart_query FROM collections WHERE id=?");
        sq.bind(1, f.sourceId);
        if (sq.step() && ! sq.isNull(0) && sq.text(0).isNotEmpty())
            return select(mergeSmart(Filter::fromVar(juce::JSON::parse(sq.text(0))), f), ids);
    }
    loadEnergyIfNeeded();
    juce::String sql;
    sql << "SELECT " << (ids != nullptr ? "s.id" : rowColumns) << " FROM samples s WHERE s.status<>3";
    struct Bind
    {
        enum { i, d, t } kind;
        juce::int64 iv = 0;
        double dv = 0.0;
        juce::String tv;
    };
    std::vector<Bind> binds;
    const auto bi = [&binds](juce::int64 v) { binds.push_back({ Bind::i, v, 0.0, {} }); };
    const auto bd = [&binds](double v) { binds.push_back({ Bind::d, 0, v, {} }); };
    const auto bt = [&binds](const juce::String& v) { binds.push_back({ Bind::t, 0, 0.0, v }); };

    std::vector<juce::int64> similarOrder;
    switch (f.source)
    {
        case Filter::Source::root: sql << " AND s.root_id=?"; bi(f.sourceId); break;
        case Filter::Source::folder:
            sql << " AND s.root_id=? AND (s.folder=? OR s.folder LIKE ? ESCAPE '\\')";
            bi(f.sourceId);
            bt(f.folderPrefix);
            bt(f.folderPrefix.replace("\\", "\\\\").replace("%", "\\%").replace("_", "\\_") + "/%");
            break;
        case Filter::Source::collection:
            sql << " AND s.id IN (SELECT sample_id FROM collection_items WHERE collection_id=?)";
            bi(f.sourceId);
            break;
        case Filter::Source::favourites: sql << " AND s.favourite=1"; break;
        case Filter::Source::recent: sql << " AND s.last_played IS NOT NULL"; break;
        case Filter::Source::dragged: sql << " AND s.dragged IS NOT NULL"; break;
        case Filter::Source::duplicates:
            sql << " AND s.hash IN (SELECT hash FROM samples WHERE hash IS NOT NULL AND hash<>'-' AND status<>3 GROUP BY hash HAVING count(*)>1)";
            break;
        case Filter::Source::similar:
        {
            const auto near = similarTo(f.sourceId, 200);
            juce::StringArray nearIds;
            nearIds.add(juce::String(f.sourceId));
            similarOrder.push_back(f.sourceId);
            for (const auto& [id, d] : near)
            {
                nearIds.add(juce::String(id));
                similarOrder.push_back(id);
            }
            sql << " AND s.id IN (" << nearIds.joinIntoString(",") << ")";
            break;
        }
        case Filter::Source::all: break;
    }

    if (f.text.trim().isNotEmpty())
    {
        // Words split where the index splits them: "hi-hat" and "lo-fi" are two words each, as tags and names are indexed.
        // A quoted run stays one phrase.
        juce::StringArray words;
        words.addTokens(f.text.trim(), " ", "\"");
        words.removeEmptyStrings();
        juce::StringArray terms;
        for (const auto& w : words)
        {
            const bool quoted = w.startsWithChar('"');
            juce::StringArray parts;
            parts.addTokens(w.removeCharacters("\"").replaceCharacters("*():^+-_/.,", "           "), " ", {});
            parts.removeEmptyStrings();
            if (quoted && ! parts.isEmpty())
                terms.add("\"" + parts.joinIntoString(" ") + "\"*");
            else
                for (const auto& p : parts)
                    terms.add("\"" + p + "\"*");
        }
        if (! terms.isEmpty())
        {
            sql << " AND s.id IN (SELECT rowid FROM samples_fts WHERE samples_fts MATCH ?)";
            bt(terms.joinIntoString(" AND "));
        }
    }
    if (f.type == 1)
        sql << " AND s.type=1";
    else if (f.type == 2)
        sql << " AND s.type=2";
    const char* effBpm = "(CASE WHEN s.pinned_bpm>0 THEN s.pinned_bpm ELSE s.bpm END)";
    if (f.bpmMin > 0.0)
    {
        sql << " AND " << effBpm << ">=?";
        bd(f.bpmMin - 1.0e-6);
    }
    if (f.bpmMax > 0.0)
    {
        sql << " AND " << effBpm << ">0 AND " << effBpm << "<=?";
        bd(f.bpmMax + 1.0e-6);
    }
    if (f.key >= 0)
    {
        sql << " AND (CASE WHEN s.pinned_key>=0 THEN s.pinned_key ELSE s.key END) IN (?,?)";
        bi(f.key);
        bi(rk::relativeKey(f.key));
    }
    if (f.fitsSession && f.sessionKey >= 0)
    {
        const auto k = rk::toMusicalKey(f.sessionKey);
        const int n = k.camelotNumber();
        const auto scale = rk::modeIntervals(k.minor ? rk::Mode::aeolian : rk::Mode::ionian);
        juce::StringArray pcs;
        for (int iv : scale)
            pcs.add(juce::String((k.tonic + iv) % 12));
        sql << " AND ((s.fit_num=0 AND s.root_pc<0)"                                     // key-free: drums, noise, fx
            << " OR s.fit_num=" << n                                                       // the key or its relative
            << " OR (s.fit_num=0 AND s.root_pc IN (" << pcs.joinIntoString(",") << ")))";
    }
    if (! f.bars.empty())
    {
        juce::StringArray b;
        for (int x : f.bars)
            b.add(juce::String(x));
        sql << " AND s.type=2 AND s.bars IN (" << b.joinIntoString(",") << ")";
    }
    if ((f.energyMin > 1 || (f.energyMax > 0 && f.energyMax < 10)) && ! sortedEnergy.empty())
    {
        const auto rawAt = [this](double pct) {
            const auto idx = static_cast<std::size_t>(juce::jlimit(0.0, 1.0, pct) * static_cast<double>(sortedEnergy.size() - 1));
            return sortedEnergy[idx];
        };
        if (sortedEnergy.size() >= static_cast<std::size_t>(nevo::library::energy::minTracksForPercentile))
        {
            if (f.energyMin > 1)
            {
                sql << " AND s.energy>=?";
                bd(rawAt((f.energyMin - 1) / 10.0));
            }
            if (f.energyMax > 0 && f.energyMax < 10)
            {
                sql << " AND s.energy<=?";
                bd(rawAt(f.energyMax / 10.0));
            }
        }
        else
        {
            if (f.energyMin > 1)
            {
                sql << " AND s.energy>=?";
                bd((f.energyMin - 1.5) / 9.0);
            }
            if (f.energyMax > 0 && f.energyMax < 10)
            {
                sql << " AND s.energy<=?";
                bd((f.energyMax - 0.5) / 9.0);
            }
        }
    }
    for (const auto& tag : f.tags)
    {
        sql << " AND s.id IN (SELECT st.sample_id FROM sample_tags st JOIN tags t ON t.id=st.tag_id WHERE t.name=?)";
        bt(tag);
    }

    // By name: the whole library walks the (covering) name index; anything narrower is quicker found by a scan and then
    // sorted, so `+` keeps SQLite off that index (else it looks up every row in name order to skip the sort).
    const bool narrowed = binds.size() > 0 || f.type != 0 || f.fitsSession || ! f.bars.empty() || f.source != Filter::Source::all;
    juce::String order = narrowed ? "+s.name COLLATE NOCASE" : "s.name COLLATE NOCASE";
    const auto& c = f.sortColumn;
    if (f.source == Filter::Source::recent)
        order = "s.last_played";
    else if (f.source == Filter::Source::dragged)
        order = "s.dragged";
    else if (f.source == Filter::Source::duplicates)
        order = "s.hash, s.id";
    else if (c == "bpm")
        order = juce::String(effBpm);
    else if (c == "key")
        order = "s.fit_num, s.fit_minor";
    else if (c == "type")
        order = "s.type, s.kind";
    else if (c == "bars")
        order = "s.bars, s.root_midi";
    else if (c == "energy")
        order = "s.energy";
    else if (c == "rating")
        order = "s.rating";
    else if (c == "duration")
        order = "s.duration";
    else if (c == "folder")
        order = "s.folder COLLATE NOCASE, s.name COLLATE NOCASE";
    else if (c == "added")
        order = "s.added";
    const bool descending = f.source == Filter::Source::recent || f.source == Filter::Source::dragged ? true : ! f.sortAscending;
    sql << " ORDER BY " << order << (descending ? " DESC" : " ASC") << ", s.id LIMIT " << juce::jlimit(1, 500000, f.limit);

    std::vector<SampleRow> out;
    Stmt s(db, sql.toRawUTF8());
    if (! s)
        return out;
    int i = 1;
    for (const auto& b : binds)
    {
        if (b.kind == Bind::i)
            s.bind(i++, b.iv);
        else if (b.kind == Bind::d)
            s.bind(i++, b.dv);
        else
            s.bind(i++, b.tv);
    }
    while (s.step())
    {
        if (ids != nullptr)
            ids->push_back(sqlite3_column_int64(s.get(), 0));
        else
            out.push_back(readRow(s.get()));
    }

    if (! similarOrder.empty())
    {
        std::map<juce::int64, std::size_t> rank;
        for (std::size_t k = 0; k < similarOrder.size(); ++k)
            rank[similarOrder[k]] = k;
        std::stable_sort(out.begin(), out.end(), [&rank](const SampleRow& a, const SampleRow& b) { return rank[a.id] < rank[b.id]; });
        if (ids != nullptr)
            std::stable_sort(ids->begin(), ids->end(), [&rank](juce::int64 a, juce::int64 b) { return rank[a] < rank[b]; });
    }
    return out;
}

std::optional<SampleRow> LibraryDatabase::row(juce::int64 id)
{
    std::scoped_lock lock(mutex);
    juce::String sql;
    sql << "SELECT " << rowColumns << " FROM samples s WHERE s.id=?";
    Stmt s(db, sql.toRawUTF8());
    s.bind(1, id);
    if (! s.step())
        return {};
    return readRow(s.get());
}

std::optional<SampleDetail> LibraryDatabase::detail(juce::int64 id)
{
    std::scoped_lock lock(mutex);
    auto r = row(id);
    if (! r)
        return {};
    SampleDetail d;
    d.row = *r;
    Stmt s(db, "SELECT s.format, s.error, s.bpm_source, s.key_source, s.rate, s.bpm_conf, s.key_conf, s.root_conf, s.tuning, "
               "s.beat_one, s.channels, s.size, d.onsets, d.overview, d.features, s.pinned_bpm, s.pinned_key, s.genre "
               "FROM samples s LEFT JOIN sample_data d ON d.id=s.id WHERE s.id=?");
    s.bind(1, id);
    if (s.step())
    {
        d.format = s.text(0);
        d.error = s.text(1);
        d.bpmSource = s.text(2);
        d.keySource = s.text(3);
        d.sampleRate = s.f64(4);
        d.bpmConfidence = s.f64(5);
        d.keyConfidence = s.f64(6);
        d.rootConfidence = s.f64(7);
        d.tuningCents = s.f64(8);
        d.beatOne = s.f64(9);
        d.channels = s.i32(10);
        d.size = s.i64(11);
        const auto onsets = s.blob(12);
        for (std::size_t k = 0; k + sizeof(float) <= onsets.getSize(); k += sizeof(float))
        {
            float v;
            std::memcpy(&v, static_cast<const char*>(onsets.getData()) + k, sizeof(float));
            d.onsets.push_back(v);
        }
        const auto ov = s.blob(13);
        std::memcpy(d.overview.data(), ov.getData(), std::min(ov.getSize(), d.overview.size()));
        const auto fe = s.blob(14);
        std::memcpy(d.features.data(), fe.getData(), std::min(fe.getSize(), d.features.size() * sizeof(float)));
        d.pinnedBpm = s.f64(15);
        d.pinnedKey = s.i32(16);
        d.genre = s.text(17);
    }
    Stmt t(db, "SELECT t.name, st.auto FROM sample_tags st JOIN tags t ON t.id=st.tag_id WHERE st.sample_id=? ORDER BY t.name");
    t.bind(1, id);
    while (t.step())
        (t.i32(1) != 0 ? d.autoTags : d.userTags).add(t.text(0));
    Stmt h(db, "SELECT t.name FROM hidden_tags h JOIN tags t ON t.id=h.tag_id WHERE h.sample_id=? ORDER BY t.name");
    h.bind(1, id);
    while (h.step())
        d.hiddenTags.add(h.text(0));
    Stmt c(db, "SELECT collection_id FROM collection_items WHERE sample_id=?");
    c.bind(1, id);
    while (c.step())
        d.collections.push_back(c.i64(0));
    return d;
}

Wave LibraryDatabase::wave(juce::int64 id)
{
    std::scoped_lock lock(mutex);
    Wave out;
    Stmt s(db, "SELECT overview, tone FROM sample_data WHERE id=?");
    s.bind(1, id);
    if (s.step())
    {
        const auto b = s.blob(0);
        std::memcpy(out.overview.data(), b.getData(), std::min(b.getSize(), out.overview.size()));
        const auto t = s.blob(1);
        std::memcpy(out.tone.data(), t.getData(), std::min(t.getSize(), out.tone.size()));
    }
    return out;
}

int LibraryDatabase::countAll()
{
    std::scoped_lock lock(mutex);
    Stmt s(db, "SELECT count(*) FROM samples WHERE status<>3");
    return s.step() ? s.i32(0) : 0;
}

int LibraryDatabase::countPending()
{
    std::scoped_lock lock(mutex);
    Stmt s(db, "SELECT count(*) FROM samples WHERE status<>3 AND version<?");
    s.bind(1, nuvo::analysis::analysisVersion);
    return s.step() ? s.i32(0) : 0;
}

void LibraryDatabase::loadEnergyIfNeeded()
{
    if (energyAt == changes.load())
        return;
    sortedEnergy.clear();
    Stmt s(db, "SELECT energy FROM samples WHERE status=1 AND energy>0 ORDER BY energy");
    while (s.step())
        sortedEnergy.push_back(s.f64(0));
    energyAt = changes.load();
}

int LibraryDatabase::energyLevel(double raw)
{
    std::scoped_lock lock(mutex);
    loadEnergyIfNeeded();
    return nevo::library::energy::level(raw, sortedEnergy);
}

// ---- User data -------------------------------------------------------------------------------------------------------
void LibraryDatabase::setRating(juce::int64 id, int rating)
{
    std::scoped_lock lock(mutex);
    Stmt s(db, "UPDATE samples SET rating=? WHERE id=?");
    s.bind(1, juce::jlimit(0, 5, rating)).bind(2, id).run();
    bump();
}

void LibraryDatabase::setFavourite(juce::int64 id, bool favourite)
{
    std::scoped_lock lock(mutex);
    Stmt s(db, "UPDATE samples SET favourite=? WHERE id=?");
    s.bind(1, favourite ? 1 : 0).bind(2, id).run();
    bump();
}

void LibraryDatabase::notePlayed(juce::int64 id)
{
    std::scoped_lock lock(mutex);
    Stmt s(db, "UPDATE samples SET last_played=?, play_count=play_count+1 WHERE id=?");
    s.bind(1, juce::Time::currentTimeMillis()).bind(2, id).run();
    bump();
}

void LibraryDatabase::noteDragged(juce::int64 id)
{
    std::scoped_lock lock(mutex);
    Stmt s(db, "UPDATE samples SET dragged=? WHERE id=?");
    s.bind(1, juce::Time::currentTimeMillis()).bind(2, id).run();
    bump();
}

void LibraryDatabase::pinBpm(juce::int64 id, double bpm)
{
    std::scoped_lock lock(mutex);
    Stmt s(db, "UPDATE samples SET pinned_bpm=? WHERE id=?");
    s.bind(1, std::max(0.0, bpm)).bind(2, id).run();
    bump();
}

void LibraryDatabase::pinKey(juce::int64 id, int key)
{
    std::scoped_lock lock(mutex);
    if (key >= 0)
    {
        const auto k = rk::toMusicalKey(key);
        Stmt s(db, "UPDATE samples SET pinned_key=?, fit_num=?, fit_minor=? WHERE id=?");
        s.bind(1, key).bind(2, k.camelotNumber()).bind(3, k.minor ? 1 : 0).bind(4, id).run();
    }
    else
    {
        Stmt q(db, "SELECT key, camelot FROM samples WHERE id=?");
        q.bind(1, id);
        int num = 0, minor = -1;
        if (q.step())
            effectiveFit(q.i32(0), q.text(1), num, minor);
        Stmt s(db, "UPDATE samples SET pinned_key=-1, fit_num=?, fit_minor=? WHERE id=?");
        s.bind(1, num).bind(2, minor).bind(3, id).run();
    }
    bump();
}

std::vector<Collection> LibraryDatabase::collections()
{
    std::scoped_lock lock(mutex);
    std::vector<Collection> out;
    Stmt s(db, "SELECT c.id, c.name, c.colour, c.smart_query, (SELECT count(*) FROM collection_items WHERE collection_id=c.id) "
               "FROM collections c ORDER BY c.sort, c.id");
    while (s.step())
        out.push_back({ s.i64(0), s.text(1), static_cast<juce::uint32>(s.i64(2)), s.text(3), s.i32(4) });
    for (auto& c : out)
        if (c.smartQuery.isNotEmpty())
        {
            Filter f;
            f.source = Filter::Source::collection;
            f.sourceId = c.id;
            f.limit = 500000;
            c.count = static_cast<int>(queryIds(f).size());
        }
    return out;
}

juce::int64 LibraryDatabase::createCollection(const juce::String& name, juce::uint32 colour, const juce::String& smartQuery)
{
    std::scoped_lock lock(mutex);
    Stmt s(db, "INSERT INTO collections(name, colour, smart_query, sort) VALUES(?,?,?,(SELECT coalesce(max(sort),0)+1 FROM collections))");
    s.bind(1, name).bind(2, static_cast<juce::int64>(colour));
    if (smartQuery.isEmpty())
        s.bindNull(3);
    else
        s.bind(3, smartQuery);
    s.run();
    bump();
    return sqlite3_last_insert_rowid(db);
}

void LibraryDatabase::renameCollection(juce::int64 id, const juce::String& name)
{
    std::scoped_lock lock(mutex);
    Stmt s(db, "UPDATE collections SET name=? WHERE id=?");
    s.bind(1, name).bind(2, id).run();
    bump();
}

void LibraryDatabase::deleteCollection(juce::int64 id)
{
    std::scoped_lock lock(mutex);
    Stmt s(db, "DELETE FROM collections WHERE id=?");
    s.bind(1, id).run();
    bump();
}

void LibraryDatabase::addToCollection(juce::int64 collection, juce::int64 sample)
{
    std::scoped_lock lock(mutex);
    Stmt s(db, "INSERT OR IGNORE INTO collection_items(collection_id, sample_id, added) VALUES(?,?,?)");
    s.bind(1, collection).bind(2, sample).bind(3, juce::Time::currentTimeMillis()).run();
    bump();
}

void LibraryDatabase::removeFromCollection(juce::int64 collection, juce::int64 sample)
{
    std::scoped_lock lock(mutex);
    Stmt s(db, "DELETE FROM collection_items WHERE collection_id=? AND sample_id=?");
    s.bind(1, collection).bind(2, sample).run();
    bump();
}

// ---- Similar ---------------------------------------------------------------------------------------------------------
void LibraryDatabase::loadFeaturesIfNeeded()
{
    if (featureCache.at == changes.load())
        return;
    featureCache.ids.clear();
    featureCache.values.clear();
    Stmt s(db, "SELECT d.id, d.features FROM sample_data d JOIN samples s ON s.id=d.id WHERE s.status=1 AND d.features IS NOT NULL");
    while (s.step())
    {
        const auto b = s.blob(1);
        if (b.getSize() != 32 * sizeof(float))
            continue;
        featureCache.ids.push_back(s.i64(0));
        const auto* f = static_cast<const float*>(b.getData());
        featureCache.values.insert(featureCache.values.end(), f, f + 32);
    }
    // Standardise each dimension over the library, so no one feature's scale dominates the distance.
    const std::size_t n = featureCache.ids.size();
    if (n > 1)
        for (std::size_t d = 0; d < 32; ++d)
        {
            double mean = 0.0, sq = 0.0;
            for (std::size_t i = 0; i < n; ++i)
                mean += featureCache.values[i * 32 + d];
            mean /= static_cast<double>(n);
            for (std::size_t i = 0; i < n; ++i)
                sq += std::pow(featureCache.values[i * 32 + d] - mean, 2.0);
            const double sd = std::sqrt(sq / static_cast<double>(n)) + 1.0e-6;
            for (std::size_t i = 0; i < n; ++i)
                featureCache.values[i * 32 + d] = static_cast<float>((featureCache.values[i * 32 + d] - mean) / sd);
        }
    featureCache.at = changes.load();
}

std::vector<std::pair<juce::int64, float>> LibraryDatabase::similarTo(juce::int64 id, int count)
{
    std::scoped_lock lock(mutex);
    loadFeaturesIfNeeded();
    std::vector<std::pair<juce::int64, float>> out;
    const auto it = std::find(featureCache.ids.begin(), featureCache.ids.end(), id);
    if (it == featureCache.ids.end())
        return out;
    const auto self = static_cast<std::size_t>(it - featureCache.ids.begin());
    const float* q = featureCache.values.data() + self * 32;
    for (std::size_t i = 0; i < featureCache.ids.size(); ++i)
    {
        if (i == self)
            continue;
        const float* v = featureCache.values.data() + i * 32;
        float d = 0.0f;
        for (int k = 0; k < 32; ++k)
            d += (v[k] - q[k]) * (v[k] - q[k]);
        out.emplace_back(featureCache.ids[i], std::sqrt(d));
    }
    const auto n = std::min<std::size_t>(static_cast<std::size_t>(count), out.size());
    std::partial_sort(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(n), out.end(),
                      [](const auto& a, const auto& b) { return a.second < b.second; });
    out.resize(n);
    return out;
}

std::vector<std::vector<juce::int64>> LibraryDatabase::duplicateGroups()
{
    std::scoped_lock lock(mutex);
    std::vector<std::vector<juce::int64>> out;
    Stmt s(db, "SELECT hash, id FROM samples WHERE status<>3 AND hash IN "
               "(SELECT hash FROM samples WHERE hash IS NOT NULL AND status<>3 GROUP BY hash HAVING count(*)>1) ORDER BY hash, id");
    juce::String last;
    while (s.step())
    {
        if (s.text(0) != last || out.empty())
            out.emplace_back();
        last = s.text(0);
        out.back().push_back(s.i64(1));
    }
    return out;
}

bool LibraryDatabase::exportJson(const juce::File& file)
{
    std::scoped_lock lock(mutex);
    juce::Array<juce::var> rows;
    Stmt s(db, "SELECT id, rel_path, folder, name, type, kind, bpm, bars, key_name, camelot, root_midi, energy, rating, favourite, "
               "(SELECT group_concat(t.name, ', ') FROM sample_tags st JOIN tags t ON t.id=st.tag_id WHERE st.sample_id=samples.id), "
               "volume_id, genre FROM samples WHERE status<>3");
    while (s.step())
    {
        auto* o = new juce::DynamicObject();
        o->setProperty("id", s.i64(0));
        o->setProperty("path", resolve(s.i64(15), s.text(1)).getFullPathName());
        o->setProperty("relPath", s.text(1));
        o->setProperty("folder", s.text(2));
        o->setProperty("name", s.text(3));
        o->setProperty("type", s.i32(4) == 2 ? "loop" : s.i32(4) == 1 ? "one-shot" : "?");
        o->setProperty("bpm", s.f64(6));
        o->setProperty("bars", s.f64(7));
        o->setProperty("key", s.text(8));
        o->setProperty("camelot", s.text(9));
        o->setProperty("rootMidi", s.f64(10));
        o->setProperty("energy", s.f64(11));
        o->setProperty("rating", s.i32(12));
        o->setProperty("favourite", s.i32(13) != 0);
        o->setProperty("tags", s.text(14));
        o->setProperty("genre", s.text(16));
        rows.add(juce::var(o));
    }
    return file.replaceWithText(juce::JSON::toString(juce::var(rows)));
}
} // namespace nuvocrate
