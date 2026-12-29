#pragma once
#include "anydrip/storage/database.hpp"
#include <sqlite3.h>

namespace anydrip {
// Borrows a cached prepared statement and leaves it reset for the next caller.
class Database::Statement {
  public:
    Statement(Database &owner, std::string_view query) {
        auto it = owner.prepared.find(query);
        if (it == owner.prepared.end()) {
            sqlite3_stmt *slot = nullptr;
            require(sqlite3_prepare_v3(owner.db, query.data(), int(query.size()), SQLITE_PREPARE_PERSISTENT,
                                       &slot, nullptr) == SQLITE_OK,
                    "State error");
            it = owner.prepared.emplace(std::string(query), slot).first;
        }
        handle = it->second;
    }
    ~Statement() { reset(); }
    Statement(const Statement &) = delete;
    Statement &operator=(const Statement &) = delete;

    void reset() {
        sqlite3_reset(handle);
        sqlite3_clear_bindings(handle);
        bound = 0;
    }

    Statement &text(const std::string &value) {
        require(sqlite3_bind_text(handle, ++bound, value.c_str(), int(value.size()),
                                  SQLITE_TRANSIENT) == SQLITE_OK,
                "State error");
        return *this;
    }
    Statement &number(std::int64_t value) {
        require(sqlite3_bind_int64(handle, ++bound, value) == SQLITE_OK, "State error");
        return *this;
    }
    bool row() {
        const int result = sqlite3_step(handle);
        require(result == SQLITE_ROW || result == SQLITE_DONE, "State busy or full");
        return result == SQLITE_ROW;
    }
    std::string column(int i) const {
        const auto *value = sqlite3_column_text(handle, i);
        return value ? std::string(reinterpret_cast<const char *>(value),
                                   std::size_t(sqlite3_column_bytes(handle, i)))
                     : std::string();
    }
    std::int64_t integer(int i) const { return sqlite3_column_int64(handle, i); }

  private:
    sqlite3_stmt *handle = nullptr;
    int bound = 0;
};

} // namespace anydrip
