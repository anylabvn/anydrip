#include "anydrip/gateway/guard.hpp"
#include <curl/curl.h>

namespace anydrip {
std::string appError(const J &j) {
    if (!j.is_object())
        return "";
    const auto type = str(j, "type");
    if ((j.contains("error") && !j["error"].is_null() && j["error"] != false) || type == "error" ||
        type == "response.failed" || str(j, "status") == "failed") {
        const auto s = lower(dump(j));
        auto has = [&](std::initializer_list<const char *> words) {
            return std::any_of(words.begin(), words.end(),
                               [&](const char *word) { return s.find(word) != std::string::npos; });
        };
        if (has({"unauthorized", "invalid_api_key", "authentication", "401"}))
            return "auth";
        if (has({"forbidden", "permission", "403"}))
            return "denied";
        if (has({"429", "rate_limit", "rate limit", "freeusagelimit", "quota"}))
            return "quota";
        if (has({"overloaded", "timeout", "fetch failed", "connection reset", "temporarily", "unavailable",
                 "server_error", "502", "503", "504"}))
            return "temporary";
        return "upstream_error";
    }
    if (type == "response.incomplete" || str(j, "status") == "incomplete")
        return "incomplete";
    return "";
}

bool retryable(const std::string &error) {
    static const std::set<std::string> safe = {
        "dns",           "connect",      "reset",        "timeout",     "truncated",
        "empty",         "empty_stream", "invalid_json", "invalid_sse", "empty_choices",
        "empty_message", "temporary",    "http_408",     "http_429",    "http_500",
        "http_502",      "http_503",     "http_504",     "http_529",    "tool_incomplete"};
    return safe.contains(error);
}

Tick retryAfter(const std::string &value) {
    constexpr int longestSec = 86400; // a header asking for more than a day is treated as a day
    if (value.empty())
        return 0;
    if (value.find_first_not_of("0123456789") == std::string::npos)
        return Tick(number(value, longestSec)) * 1000;
    const auto date = curl_getdate(value.c_str(), nullptr);
    return std::clamp<Tick>(Tick(date) * 1000 - epoch(), 0, Tick(longestSec) * 1000);
}
} // namespace anydrip
