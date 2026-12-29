#include "codes.hpp"
#include <unordered_set>

namespace anydrip {
std::string safeError(const std::string &error) {
    static const std::unordered_set<std::string_view> known = {
        "dns", "tls", "timeout", "connect", "reset", "truncated", "empty", "proxy", "cancelled", "deadline",
        "queue_timeout", "circuit_open", "draining", "overload", "route", "provider_unavailable",
        "provider_disabled", "provider_cooldown", "provider_paused", "provider_proving", "proxy_unavailable",
        "unauthorized", "auth", "denied", "quota", "buffer_limit", "content_type", "invalid_json", "invalid_sse",
        "tool_incomplete", "incomplete", "transport", "response", "unavailable", "cooldown", "paused",
        "empty_stream", "empty_choices", "empty_message", "event_too_large", "temporary", "upstream_error",
        "invalid_candidate"};
    if (error.empty() || known.contains(error))
        return error;
    if (error.size() == 8 && error.starts_with("http_") && error[5] >= '1' && error[5] <= '5' &&
        error[6] >= '0' && error[6] <= '9' && error[7] >= '0' && error[7] <= '9')
        return error;
    return error.starts_with("transport_") ? "transport" : "response";
}

bool localError(const std::string &error) {
    static const std::unordered_set<std::string_view> local = {"cancelled", "deadline",     "queue_timeout",
                                                               "circuit_open", "draining", "overload", "buffer_limit"};
    return local.contains(error);
}
} // namespace anydrip
