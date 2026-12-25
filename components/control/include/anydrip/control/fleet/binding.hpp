#pragma once
#include "anydrip/gateway/output_target.hpp"
#include "anydrip/control/fleet/state.hpp"
#include "anydrip/proxy/supply.hpp"

namespace anydrip {
// Decides which proxy each member holds. A binding only moves when its proxy is
// definitely unusable, never because of what the upstream answered.
bool bindProxies(std::map<std::string, FleetState> &fleets, const std::vector<ProxyView> &proxies,
                 const FleetDefaults &defaults);
// Proxies the fleets need, without reserve.
int proxyNeed(const std::map<std::string, FleetState> &fleets);
// Usable proxies a member may use per request, its own binding first.
std::vector<std::string> routesFor(const std::map<std::string, FleetState> &fleets, const FleetState &fleet,
                                   const Member &member, const std::vector<ProxyView> &proxies);

struct ReplaceFacts {
    std::map<std::string, int> writeErrors; // member -> consecutive rejected 9Router writes
    std::set<std::string> provisioned;
    Tick at = 0;
    bool probeConfigured = true;            // proxies can be checked on their own
    Tick backoffMs = 0, backoffMaxMs = 0;   // between successors that could not be reached
};

// What one call through a member's own path says about that path.
enum class Proof {
    Proven,      // the AI service answered
    ServiceDown, // it answered with a server error: nothing proven, keep the member
    Unreachable, // no answer, or the proxy failed
    Refused      // 401/403/429: freeze, never try another identity
};
Proof judgeProof(const OutputOutcome &outcome);
// Drops a successor that could not be reached; the predecessor avoids its proxy next time.
bool discardSuccessor(FleetState &state, const std::string &memberId, Tick at);
bool attemptsExhausted(const FleetState &state, const Recovery &recovery, Tick at);
bool attemptAllowed(const FleetState &state, const Recovery &recovery, const ReplaceFacts &facts);

// Member lifecycle: a technically broken member gets a successor (or a new proxy, or
// stops), as the fleet asks. Answers 401/403/429 are never breakage.
bool replaceMembers(std::map<std::string, FleetState> &fleets, const std::vector<ProxyView> &proxies,
                    const ReplaceFacts &facts, const FleetDefaults &defaults);
// The successor is ready and verified: it takes the place, the old member is removed.
bool promote(FleetState &state, const std::set<std::string> &ready, Tick at);
const Member *successorOf(const FleetState &state, const std::string &memberId);
bool allowanceLeft(const FleetState &state, const Recovery &recovery, Tick at);
} // namespace anydrip
