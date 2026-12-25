#pragma once
#include "anydrip/control/api_error.hpp"

namespace anydrip {
class Settings;

struct Recovery {
    int proxyFailures = 1, proxyPauseSec = 0, providerPauseSec = 0, rateLimitWaitSec = 0;
    std::string onFailure = "replace"; // replace | rebind-proxy | stop
    int replaceAfterFailures = 1, maxReplacementsPerHour = 0;
    int maxProbeAttemptsPerHour = 0;
};

struct FleetDefaults {
    Recovery recovery;
    int maxMembers = 1;
    static FleetDefaults from(const Settings &settings);
};

// The goal the user declares. The app owns everything needed to keep it true.
struct Fleet {
    std::string id, name;
    bool enabled = true;
    int count = 1;
    std::string combo, strategy = "fallback";
    std::string kind = "openai-compatible", apiType = "chat", baseUrl, keyEnv;
    std::vector<std::string> models;
    std::string proxyMode = "exclusive";
    std::vector<std::string> protocols; // empty: every protocol the supply allows
    std::string clientHeader, machineHeader, userAgent;
    J recoveryOverrides = J::object();

    bool direct() const { return proxyMode == "direct"; }
    bool exclusive() const { return proxyMode == "exclusive"; }
    bool perRequest() const { return proxyMode == "round-robin" || proxyMode == "random"; }
    Recovery recovery(const FleetDefaults &defaults) const;
    J json() const;
};

// Validates user input. An empty id gets a new one.
Fleet parseFleet(const J &body, const FleetDefaults &defaults);
// Cross-fleet rules: unique names, one strategy per combo.
void checkAgainst(const Fleet &fleet, const std::vector<const Fleet *> &others);
std::string memberKeyEnv(const Fleet &fleet, int index);
std::string upstreamAuthority(const std::string &baseUrl); // "host:port", empty when invalid
} // namespace anydrip
