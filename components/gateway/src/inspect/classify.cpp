#include "anydrip/gateway/guard.hpp"
#include "anydrip/core/settings.hpp"
#include <curl/curl.h>
#include <unordered_set>

namespace anydrip {
namespace {
// The longest wait the settings schema lets an operator configure. Reusing the declared maximum keeps
// the ceiling in one place: a header asking for more than we would ever wait is treated as that long,
// never as decades and never as a literal buried here.
Tick longestRetrySec() {
    static const Tick seconds = [] {
        for (const auto &spec : Settings::schema()["settings"])
            if (str(spec, "key") == "fleet.rateLimitWaitSec")
                return Tick(spec.value("max", 0));
        return Tick(0);
    }();
    return seconds;
}
} // namespace

std::string appError(const J &j) {
    if (!j.is_object())
        return "";
    const auto type = str(j, "type");
    if ((j.contains("error") && !j["error"].is_null() && j["error"] != false) || type == "error" ||
        type == "response.failed" || str(j, "status") == "failed") {
        // Safe: this body arrived through parseBody, so its depth is already bounded.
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
    static const std::unordered_set<std::string_view> safe = {
        "dns",           "connect",      "reset",        "timeout",     "truncated",
        "empty",         "empty_stream", "invalid_json", "invalid_sse", "empty_choices",
        "empty_message", "temporary",    "http_408",     "http_429",    "http_500",
        "http_502",      "http_503",     "http_504",     "http_529",    "tool_incomplete"};
    return safe.contains(error);
}

Tick retryWaitMs(Tick baseMs, int tries, Tick attemptMs, int status) {
    const int step = std::max(0, tries - 1);
    const Tick base = baseMs << step;
    if (status == 429)
        return base;
    const Tick floor = std::min<Tick>(base, Tick(25) << step);
    return std::clamp<Tick>(attemptMs, floor, base);
}

Tick retryAfter(const std::string &value) {
    const auto ceiling = longestRetrySec();
    if (value.empty())
        return 0;
    if (value.find_first_not_of("0123456789") == std::string::npos) {
        // A number too large for an int is the ceiling, not a small default: 999999999 s is not a wait.
        const auto digits = value.substr(0, std::min<std::size_t>(value.size(), 10));
        return std::min<Tick>(Tick(number(digits, int(ceiling))), ceiling) * 1000;
    }
    const auto date = curl_getdate(value.c_str(), nullptr);
    return std::clamp<Tick>(Tick(date) * 1000 - epoch(), 0, ceiling * 1000);
}
} // namespace anydrip
