#pragma once
#include "anydrip/core/base.hpp"
struct sqlite3;

namespace anydrip {
struct Database {
    sqlite3 *db = nullptr;
    int limit = 10000;
    Database(const std::string &path);
    ~Database();
    void sql(const char *query);
    Database(const Database &) = delete;
    Database &operator=(const Database &) = delete;

    void put(std::string k, const J &v);
    void erase(std::string k);
    J get(std::string k, J def = J::object());
    J all(std::string prefix);
    void event(J j);
    J search(J q);
};

} // namespace anydrip
