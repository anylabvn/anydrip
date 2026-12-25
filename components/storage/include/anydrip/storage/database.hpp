#pragma once
#include "anydrip/core/base.hpp"
struct sqlite3;
struct sqlite3_stmt;

namespace anydrip {
// One SQLite state file: a JSON key/value table and a bounded, filterable event log.
// Safe to call from several threads; a transaction holds the lock for its duration.
struct Database {
    explicit Database(const std::string &path);
    ~Database();
    Database(const Database &) = delete;
    Database &operator=(const Database &) = delete;

    void sql(const char *query);
    // Commits when work returns, rolls back and rethrows when it throws. Not nestable.
    void transaction(const std::function<void()> &work);

    void put(std::string k, const J &v);
    void erase(std::string k);
    J get(std::string k, J def = J::object());
    J all(std::string prefix);

    // Fields used for filtering: at, level, area, trace, fleet, provider, proxy.
    void event(J j);
    // {filter:{level,area,trace,fleet,provider,proxy,text},before,limit} -> {rows,next}
    J events(const J &query);
    // days == 0 keeps events until the row limit is reached.
    void retention(int maxRows, int days);

  private:
    class Statement;
    sqlite3 *db = nullptr;
    std::map<std::string, sqlite3_stmt *> prepared;
    std::recursive_mutex mutex;
    int maxRows = 10000, maxDays = 0;
    std::uint64_t inserted = 0;

    void migrate();
    void prune();
};

} // namespace anydrip
