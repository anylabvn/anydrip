#pragma once
#include "anydrip/core/base.hpp"

namespace anydrip {
std::string appError(const J &j);
bool argumentsOK(std::string s);
bool completeCalls(const J &list);
std::string validateJson(const std::string &body, std::string path);
struct Events {
    std::string line, data, event, error;
    bool cr = false, first = true, valid = false, terminal = false, meaningful = false;
    std::map<std::string, std::string> args;
    std::set<std::string> names, started, finished;
    std::size_t bytes = 0;
    void dispatch();
    void feed(std::string_view v);
    std::string finish(bool strict);
};
bool retryable(std::string err);
Tick retryAfter(std::string s);

} // namespace anydrip
