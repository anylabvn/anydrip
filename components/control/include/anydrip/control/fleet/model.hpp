#pragma once
#include "anydrip/control/api_error.hpp"

namespace anydrip {
class Settings;

struct Recovery {
    int proxyFailures = 1, proxyPauseSec = 0, providerPauseSec = 0, rateLimitWaitSec = 0;
    std::string onFailure = "replace"; // replace | rebind-proxy | stop
    std::string onRefusal = "replace"; // wait | replace
    int replaceAfterFailures = 1, maxReplacementsPerHour = 0;
    int maxProbeAttemptsPerHour = 0;
    int refusalStreakBeforeStop = 2; // 0: never stop on repeated refusals
    bool proveBeforeServing = false; // only members proven by their own probe join the pool
    // A refused identity is replaced only when the operator asks for it.
    bool replacesRefusals() const { return onRefusal == "replace"; }
};

struct FleetDefaults {
    Recovery recovery;
    int maxMembers = 1;
    int subnetCap = 0; // bound exits sharing one /24 (IPv4) or /64 (IPv6); 0: no cap
    static FleetDefaults from(const Settings &settings);
};

// The goal the user declares. The app owns everything needed to keep it true.
struct Fleet {
    std::string id, name; // name: provider name in 9Router and model prefix for clients
    bool enabled = true;
    int count = 1;
    std::string kind = "openai-compatible", apiType = "chat", baseUrl, keyEnv;
    std::vector<std::string> models;
    std::string proxyMode = "exclusive";
    std::vector<std::string> protocols; // empty: every protocol the supply allows
    std::string clientHeader, machineHeader, userAgent;
    J recoveryOverrides = J::object();

    bool noAuth() const { return keyEnv.empty(); } // the AI service needs no upstream credential
    bool direct() const { return proxyMode == "direct"; }
    bool exclusive() const { return proxyMode == "exclusive"; }
    bool perRequest() const { return proxyMode == "round-robin" || proxyMode == "random"; }
    Recovery recovery(const FleetDefaults &defaults) const;
    J json() const;
};

// Validates user input. An empty id gets a new one.
Fleet parseFleet(const J &body, const FleetDefaults &defaults);
// Cross-fleet rules: unique names.
void checkAgainst(const Fleet &fleet, const std::vector<const Fleet *> &others);
// A member must reach the AI service, never this app's own 9Router or bridge.
void checkUpstream(const Fleet &fleet, const std::string &routerUrl, const std::string &bridgeBase,
                   const std::string &inputUrl = "");
std::string memberKeyEnv(const Fleet &fleet, int index);
std::string upstreamAuthority(const std::string &baseUrl); // "host:port", empty when invalid
} // namespace anydrip
