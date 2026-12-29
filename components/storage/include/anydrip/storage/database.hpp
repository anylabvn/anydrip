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
    // Events are batched into one transaction; reads, transactions and flush() write them first.
    void event(J j);
    void flush();
    // {filter:{level,area,trace,fleet,provider,proxy,text},before,limit} -> {rows,next}
    J events(const J &query);
    // days == 0 keeps events until the row limit is reached.
    void retention(int maxRows, int days);

  private:
    class Statement;
    static constexpr std::uint64_t pruneEvery = 64; // amortises the delete over inserts
    struct PendingEvent {
        std::int64_t at = 0;
        std::string area, level, trace, fleet, provider, proxy, body;
    };
    struct PreparedLess {
        using is_transparent = void;
        bool operator()(std::string_view a, std::string_view b) const { return a < b; }
    };
    sqlite3 *db = nullptr;
    std::map<std::string, sqlite3_stmt *, PreparedLess> prepared;
    std::recursive_mutex mutex;
    int maxRows = 10000, maxDays = 0;
    std::uint64_t inserted = 0;
    std::vector<PendingEvent> pending;
    bool inTransaction = false;
    Tick retryAt = 0; // a failed flush backs off so a locked file cannot stall callers

    void migrate();
    void exec(const char *query);
    void flushLocked();
    void insertLocked(const PendingEvent &row);
    void pruneLocked();
};

} // namespace anydrip
