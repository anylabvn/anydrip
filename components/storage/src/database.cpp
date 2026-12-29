#include "statement.hpp"

namespace anydrip {
namespace {
// Raise when the tables change, and add the matching step in migrate().
constexpr int schemaVersion = 1;
constexpr int busyTimeoutMs = 2000; // another process briefly holding the file
constexpr Tick flushBackoffMs = 5000; // after a failed flush, retry no sooner than this
constexpr auto insertEventSql = "INSERT INTO events(at,area,level,trace,fleet,provider,proxy,body) "
                                "VALUES(?,?,?,nullif(?,''),nullif(?,''),nullif(?,''),nullif(?,''),?)";
} // namespace

Database::Database(const std::string &path) {
    std::filesystem::create_directories(path);
    if (sqlite3_open((path + "/gateway.sqlite").c_str(), &db) != SQLITE_OK) {
        sqlite3_close(db);
        throw std::runtime_error("Cannot open state");
    }
    try {
        sqlite3_busy_timeout(db, busyTimeoutMs);
        sql("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA temp_store=MEMORY;"
            "PRAGMA wal_autocheckpoint=1000; PRAGMA journal_size_limit=8388608;");
        migrate();
    } catch (...) {
        for (auto &[_, statement] : prepared)
            sqlite3_finalize(statement);
        sqlite3_close(db);
        throw;
    }
}

Database::~Database() {
    try {
        std::scoped_lock lock(mutex);
        flushLocked();
    } catch (...) {
    }
    for (auto &[_, statement] : prepared)
        sqlite3_finalize(statement);
    sqlite3_close(db);
}

void Database::migrate() {
    int version = 0;
    {
        Statement query(*this, "PRAGMA user_version");
        if (query.row())
            version = int(query.integer(0));
    }
    require(version <= schemaVersion, "State was written by a newer AnyDrip");
    if (version == schemaVersion)
        return;
    transaction([&] {
        // Version 0 may already hold the two original tables; keep their rows.
        sql("CREATE TABLE IF NOT EXISTS data(k TEXT PRIMARY KEY,v TEXT NOT NULL);"
            "CREATE TABLE IF NOT EXISTS events(id INTEGER PRIMARY KEY,at INTEGER,area TEXT,body TEXT);"
            "ALTER TABLE events ADD COLUMN level TEXT;"
            "ALTER TABLE events ADD COLUMN trace TEXT;"
            "ALTER TABLE events ADD COLUMN fleet TEXT;"
            "ALTER TABLE events ADD COLUMN provider TEXT;"
            "ALTER TABLE events ADD COLUMN proxy TEXT;"
            "UPDATE events SET level=CASE WHEN coalesce(json_extract(body,'$.error'),'')<>'' "
            "OR coalesce(json_extract(body,'$.status'),0)>=400 THEN 'error' ELSE 'info' END,"
            "trace=json_extract(body,'$.trace'),fleet=json_extract(body,'$.fleet'),"
            "provider=json_extract(body,'$.provider'),"
            "proxy=coalesce(json_extract(body,'$.proxy'),json_extract(body,'$.endpoint')) "
            "WHERE json_valid(body);"
            "CREATE INDEX IF NOT EXISTS by_area ON events(area,id);"
            "CREATE INDEX by_level ON events(level,id);"
            "CREATE INDEX by_trace ON events(trace,id) WHERE trace IS NOT NULL;"
            "CREATE INDEX by_fleet ON events(fleet,id) WHERE fleet IS NOT NULL;"
            "CREATE INDEX by_provider ON events(provider,id) WHERE provider IS NOT NULL;"
            "CREATE INDEX by_proxy ON events(proxy,id) WHERE proxy IS NOT NULL;"
            "CREATE INDEX by_at ON events(at);"
            "PRAGMA user_version=1;");
    });
}

void Database::exec(const char *query) {
    require(sqlite3_exec(db, query, nullptr, nullptr, nullptr) == SQLITE_OK, "State write failed");
}

void Database::sql(const char *query) {
    std::scoped_lock lock(mutex);
    if (!inTransaction)
        flushLocked();
    exec(query);
}

void Database::transaction(const std::function<void()> &work) {
    std::scoped_lock lock(mutex);
    require(!inTransaction, "State error");
    flushLocked();
    exec("BEGIN IMMEDIATE");
    inTransaction = true;
    try {
        work();
        exec("COMMIT");
        inTransaction = false;
    } catch (...) {
        sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
        inTransaction = false;
        throw;
    }
}

void Database::flush() {
    std::scoped_lock lock(mutex);
    flushLocked();
}

void Database::flushLocked() {
    if (pending.empty() || now() < retryAt)
        return;
    try {
        exec("BEGIN IMMEDIATE");
    } catch (...) {
        retryAt = now() + flushBackoffMs;
        throw;
    }
    const auto before = inserted;
    try {
        Statement insert(*this, insertEventSql);
        for (const auto &row : pending) {
            insert.reset();
            insert.number(row.at).text(row.area).text(row.level);
            insert.text(row.trace).text(row.fleet).text(row.provider).text(row.proxy).text(row.body).row();
            ++inserted;
        }
        if (inserted / pruneEvery != before / pruneEvery)
            pruneLocked();
        exec("COMMIT");
        pending.clear();
        retryAt = 0;
    } catch (...) {
        sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
        inserted = before;
        pending.clear();
        retryAt = now() + flushBackoffMs;
        throw;
    }
}

void Database::insertLocked(const PendingEvent &row) {
    Statement insert(*this, insertEventSql);
    insert.number(row.at).text(row.area).text(row.level);
    insert.text(row.trace).text(row.fleet).text(row.provider).text(row.proxy).text(row.body).row();
}

void Database::put(std::string k, const J &v) {
    std::scoped_lock lock(mutex);
    Statement(*this, "INSERT OR REPLACE INTO data VALUES(?,?)").text(k).text(dump(v)).row();
}

void Database::erase(std::string k) {
    std::scoped_lock lock(mutex);
    Statement(*this, "DELETE FROM data WHERE k=?").text(k).row();
}

J Database::get(std::string k, J def) {
    std::scoped_lock lock(mutex);
    if (!inTransaction)
        flushLocked();
    Statement query(*this, "SELECT v FROM data WHERE k=?");
    return query.text(k).row() ? J::parse(query.column(0)) : def;
}

J Database::all(std::string prefix) {
    std::scoped_lock lock(mutex);
    if (!inTransaction)
        flushLocked();
    Statement query(*this, "SELECT k,v FROM data WHERE k GLOB ?");
    query.text(prefix + "*");
    J result = J::object();
    while (query.row())
        result[query.column(0).substr(prefix.size())] = J::parse(query.column(1));
    return result;
}

} // namespace anydrip
