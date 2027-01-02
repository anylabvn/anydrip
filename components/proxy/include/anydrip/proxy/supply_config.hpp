#pragma once
#include "anydrip/proxy/state.hpp"

namespace anydrip {
class Settings;

// A real request to the AI service of an enabled fleet, sent through a proxy before the proxy
// joins the pool. A 429 means this exit IP has no quota left, so the proxy is cooled instead.
struct ProviderProbe {
    std::string url, body;
    std::vector<std::pair<std::string, std::string>> headers;
    Tick rateLimitWaitMs = 0;
    bool keyed = false; // the request carries a credential: 401/403 is about the key, not the IP
    bool freshSession = false; // mint a fresh session id per attempt instead of reusing an exhausted one
    bool active() const { return !url.empty(); }
    bool operator==(const ProviderProbe &other) const = default;
};

struct SupplyConfig {
    ProxyPolicy policy; // trustedSources is filled from the stored sources
    std::string probeUrl;
    std::string exitIpUrl; // echo endpoint that returns the exit address; empty: skip that check
    bool checkProvider = false; // check proxies with the fleet's AI service instead of probeUrl
    int reserve = 0, checkConcurrency = 1, checkConcurrencyMin = 1, probeTimeoutMs = 0;
    int checkBatch = 1, fetchConcurrency = 1, fetchTimeoutMs = 0, maxEntries = 0;
    std::size_t sourceBytes = 0;
    Tick recheckMs = 0;       // 0: admitted proxies are not rechecked on a timer
    Tick sourceRefreshMs = 0; // 0: sources are fetched only while short of demand
    Tick backoffMs = 0, backoffMaxMs = 0; // pause after a search round that fell short
    static SupplyConfig from(const Settings &settings, const std::string &probeOverride);
};
} // namespace anydrip
