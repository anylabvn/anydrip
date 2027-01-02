#include "anydrip/control/fleet/health.hpp"
#include <unordered_set>
#include "anydrip/proxy/state.hpp"

namespace anydrip {
namespace {
constexpr Tick msPerSecond = 1000;
constexpr int firstSuccess = 200, firstClientError = 400, unauthorized = 401, forbidden = 403,
              tooManyRequests = 429, firstServerError = 500;

bool local(const std::string &error) { return raisedLocally(error); }
} // namespace

bool raisedLocally(const std::string &error) {
    static const std::unordered_set<std::string_view> codes = {
        "cancelled", "deadline", "queue_timeout", "circuit_open", "draining", "overload", "buffer_limit",
        "provider_unavailable", "provider_disabled", "provider_cooldown", "provider_paused", "provider_proving",
        "proxy_unavailable", "unauthorized", "local_capacity", "shutdown", "invalid_candidate"};
    return codes.contains(error);
}

namespace {
bool transient(const std::string &error) {
    static const std::unordered_set<std::string_view> codes = {"dns",   "tls",   "timeout", "connect", "reset",
                                                "truncated", "empty", "proxy",   "transport"};
    return codes.contains(error);
}

// A refusal (auth or quota) is a decision of the provider about this identity, not breakage:
// it keeps its cause and its wait, and late results must not undo either.
bool refusing(const MemberHealth &h) {
    return h.circuit == "paused" || (h.circuit == "cooldown" && h.cause == "rate_limit");
}

void cool(MemberHealth &h, const char *cause, Tick until) {
    if (h.circuit == "paused")
        return;
    if (h.circuit == "cooldown" && h.cause == "rate_limit" && std::string_view(cause) != "rate_limit")
        return;
    h.cause = cause;
    h.circuit = "cooldown";
    h.until = std::max(h.until, until);
}
} // namespace

void expireHealth(MemberHealth &h, Tick at) {
    if (h.circuit != "cooldown" || h.until > at)
        return;
    h.circuit = "closed";
    h.cause.clear();
    h.until = 0;
    h.consecutive = 0;
}

void retryHealth(MemberHealth &h) {
    h.circuit = "closed";
    h.cause.clear();
    h.until = 0;
    h.consecutive = 0;
    h.streak = 0;
    h.streakSince = 0;
    h.lastError.clear();
}

HealthEffect applyOutcome(MemberHealth &h, const OutputOutcome &outcome, const Recovery &recovery, Tick at) {
    if (outcome.cancelled || local(outcome.error) || (outcome.shielded && !outcome.established))
        return HealthEffect::Ignored;
    expireHealth(h, at);
    ++h.requests;
    h.lastStatus = outcome.status;
    h.lastError = outcome.error;
    const int status = outcome.status;
    if (status == unauthorized || status == forbidden || outcome.error == "auth" || outcome.error == "denied") {
        ++h.failures;
        h.circuit = "paused";
        h.cause = "auth";
        h.until = 0;
        h.consecutive = 0; // a refusal says nothing about connectivity
        return HealthEffect::Paused;
    }
    if (status == tooManyRequests || outcome.error == "quota") {
        ++h.failures;
        h.consecutive = 0; // the wait is the whole answer here; earlier errors are not a trend
        // The free tier refills at UTC midnight; Retry-After is jittered by the service and can
        // only lengthen the wait, never shorten it below the next reset.
        cool(h, "rate_limit",
             at + std::max<Tick>({recovery.rateLimitWaitSec * msPerSecond, outcome.retryAfterMs,
                                  msUntilUtcMidnight(at)}));
        return HealthEffect::RateLimited;
    }
    if (outcome.error.empty() && status >= firstSuccess && status < firstClientError) {
        h.lastOkAt = at;
        h.streak = 0;
        h.streakSince = 0;
        h.consecutive = 0; // a late success never reopens an auth or quota circuit
        return HealthEffect::Success;
    }
    ++h.failures;
    if (outcome.proxyFailure && !outcome.proxy.empty())
        return HealthEffect::ProxyFailure;
    if (status >= firstServerError || transient(outcome.error)) {
        if (!h.streak++)
            h.streakSince = at;
        // A late result never counts toward replacement while a refusal is in force.
        if (!refusing(h) && ++h.consecutive >= recovery.replaceAfterFailures)
            cool(h, "provider_errors", at + recovery.providerPauseSec * msPerSecond);
        return HealthEffect::ProviderFailure;
    }
    return HealthEffect::Ignored; // a rejected request says nothing about the provider
}
} // namespace anydrip
