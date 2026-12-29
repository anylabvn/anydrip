#pragma once
#include "anydrip/core/base.hpp"

namespace anydrip {
// One way to reach the provider for one exchange: a proxy bound to one identity, with that member's
// own upstream credential. The relay tries these in order inside a single exchange.
struct OutputCandidate {
    std::string member; // pool member this candidate belongs to; reported in the outcome
    std::string url;    // absolute upstream URL including the API path
    enum class Auth { Bearer, ApiKey, None } auth = Auth::Bearer; // None: no credential
    std::string credential;
    Headers identity;       // identity headers; replace any client copy
    std::string userAgent;  // empty: keep the client's
    std::string proxy;      // raw route; empty only when the fleet is direct
    std::string transportProxy; // loopback CONNECT relay URL; empty: the relay dials `proxy` itself
};

// One bridge call to forward. The relay picks the candidate, so no member appears in the request.
struct OutputTarget {
    std::string requestId; // empty: generated
    std::string fleet, provider;
    std::vector<OutputCandidate> candidates; // ordered, best first; one candidate is a list of one
    bool proxyRequired = true;               // only an explicit direct fleet sets false
    Tick timeoutMs = 0;                      // 0: the relay's configured provider call timeout
    std::vector<std::string> inputModels;    // client model names that can reach this provider
};

struct Correlation {
    std::string trace;     // empty: unlinked
    bool inferred = false; // matched because exactly one input request could be the cause
};

// What one candidate attempt produced, for per-member blame on the control side.
struct OutputAttempt {
    std::string member, proxy, error;
    int status = 0;
    Tick ms = 0, retryAfterMs = 0;
    bool shielded = false, established = false, proxyFailure = false;
};

// Facts observed for one exchange. `member` and `proxy` name the candidate that produced the final
// result (the last one attempted); `tries` carries every attempt in order.
struct OutputOutcome {
    std::string requestId, fleet, provider, member, proxy, error;
    int status = 0, attempts = 0;
    bool cancelled = false, committed = false, shielded = false, established = false, proxyFailure = false;
    bool probe = false; // this exchange was the member's own verification probe
    std::vector<OutputAttempt> tries;
    Tick retryAfterMs = 0, ms = 0, ttfbMs = 0;
};
using OutputDone = std::function<void(const OutputOutcome &)>;
} // namespace anydrip
