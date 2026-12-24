#include "anydrip/storage/database.hpp"
#include <sqlite3.h>

namespace anydrip {
namespace {
struct Statement {
    sqlite3_stmt *s = nullptr;
    Statement(sqlite3 *db, const char *q, std::initializer_list<std::string> args) {
        require(sqlite3_prepare_v2(db, q, -1, &s, nullptr) == SQLITE_OK, "State error");
        int i = 0;
        for (auto &a : args)
            sqlite3_bind_text(s, ++i, a.c_str(), int(a.size()), SQLITE_TRANSIENT);
    }
    ~Statement() { sqlite3_finalize(s); }
    bool row() {
        int rc = sqlite3_step(s);
        require(rc == SQLITE_ROW || rc == SQLITE_DONE, "State busy or full");
        return rc == SQLITE_ROW;
    }
    std::string col(int i) { return (const char *)sqlite3_column_text(s, i); }
};
} // namespace
Database::Database(const std::string &path) {
    std::filesystem::create_directories(path);
    require(sqlite3_open((path + "/gateway.sqlite").c_str(), &db) == SQLITE_OK, "Cannot open state");
    sqlite3_busy_timeout(db, 2000);
    sql("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; CREATE TABLE IF NOT EXISTS data(k TEXT "
        "PRIMARY KEY,v TEXT NOT NULL); CREATE TABLE IF NOT EXISTS events(id INTEGER PRIMARY KEY,at "
        "INTEGER,area TEXT,body TEXT); CREATE INDEX IF NOT EXISTS by_area ON events(area,id);");
}

Database::~Database() {
    sqlite3_close(db);
}

void Database::sql(const char *query) {
    require(sqlite3_exec(db, query, nullptr, nullptr, nullptr) == SQLITE_OK, "State write failed");
}

void Database::put(std::string k, const J &v) {
    Statement s(db, "INSERT OR REPLACE INTO data VALUES(?,?)", {k, dump(v)});
    s.row();
}

void Database::erase(std::string k) {
    Statement s(db, "DELETE FROM data WHERE k=?", {k});
    s.row();
}

J Database::get(std::string k, J def) {
    Statement s(db, "SELECT v FROM data WHERE k=?", {k});
    return s.row() ? J::parse(s.col(0)) : def;
}

J Database::all(std::string prefix) {
    Statement s(db, "SELECT k,v FROM data WHERE k GLOB ?", {prefix + "*"});
    J o = J::object();
    while (s.row())
        o[s.col(0).substr(prefix.size())] = J::parse(s.col(1));
    return o;
}

void Database::event(J j) {
    if (!j.contains("at"))
        j["at"] = epoch();
    Statement s(db, "INSERT INTO events(at,area,body) VALUES(?,?,?)",
                {dump(j["at"]), str(j, "area"), dump(j)});
    s.row();
    if (sqlite3_last_insert_rowid(db) % 64 == 0) {
        Statement prune(db, "DELETE FROM events WHERE id <= (SELECT MAX(id) FROM events)-?",
                        {std::to_string(limit)});
        prune.row();
    }
}

J Database::search(J q) {
    Statement s(db,
                "SELECT body FROM events WHERE (?='' OR area=?) AND instr(lower(body),lower(?))>0 "
                "ORDER BY id DESC LIMIT ? OFFSET ?",
                {str(q, "area"), str(q, "area"), str(q, "q"),
                 std::to_string(std::clamp(q.value("limit", 100), 1, 5000)),
                 std::to_string(std::max(0, q.value("offset", 0)))});
    J result = J::array();
    while (s.row())
        result.push_back(J::parse(s.col(0)));
    return result;
}

} // namespace anydrip
