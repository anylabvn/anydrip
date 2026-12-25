#pragma once
#include "anydrip/core/base.hpp"

namespace anydrip {
// One authenticated bridge call to forward upstream exactly once.
struct OutputTarget {
    std::string requestId; // empty: generated
    std::string fleet, provider;
    std::string url; // absolute upstream URL including the API path
    enum class Auth { Bearer, ApiKey } auth = Auth::Bearer;
    std::string credential;
    Headers identity;        // application identity headers; replace any client copy
    std::string userAgent;   // empty: keep the client's
    bool proxyRequired = true; // only an explicit direct fleet sets false
    std::string proxy;          // selected raw route, reported in the outcome
    std::string transportProxy; // loopback CONNECT relay URL; empty: use `proxy` itself
    std::vector<std::string> inputModels; // client model names that can reach this provider
};

struct Correlation {
    std::string trace;     // empty: unlinked
    bool inferred = false; // matched because exactly one input request could be the cause
};

// Facts observed for one forward. The output side never retries, reroutes or changes identity.
struct OutputOutcome {
    std::string requestId, fleet, provider, proxy, error;
    int status = 0;
    bool cancelled = false, committed = false, shielded = false, established = false, proxyFailure = false;
    Tick retryAfterMs = 0, ms = 0, ttfbMs = 0;
};
using OutputDone = std::function<void(const OutputOutcome &)>;
} // namespace anydrip
