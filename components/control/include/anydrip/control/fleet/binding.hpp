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
// Usable proxies a member may use per request, its own binding first. `index` maps url to the
// same view as `proxies`, so a bound member's single route is found without scanning the pool.
std::vector<std::string> routesFor(const std::map<std::string, FleetState> &fleets, const FleetState &fleet,
                                   const Member &member, const std::vector<ProxyView> &proxies,
                                   const std::map<std::string, const ProxyView *> *index = nullptr);
// routesFor for every member, built in one pass over the inventory (member id -> routes).
std::map<std::string, std::vector<std::string>> allRoutes(const std::map<std::string, FleetState> &fleets,
                                                          const std::vector<ProxyView> &proxies);

// What a direct call to proxy.checkUrl showed, with no proxy and no fleet traffic.
enum class CheckAddress { Unknown, Reachable, Unreachable };

struct ReplaceFacts {
    std::map<std::string, int> writeErrors; // member -> consecutive rejected 9Router writes
    std::set<std::string> provisioned;
    Tick at = 0;
    bool probeConfigured = true;            // proxies can be checked on their own
    Tick backoffMs = 0, backoffMaxMs = 0;   // between successors that could not be reached
    CheckAddress checkAddress = CheckAddress::Unknown; // last direct call to that address
    bool groupDown = false;                 // every active member is failing right now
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
// Every active member of a fleet broke at once: only a direct call to the check address can
// tell a dead proxy from a dead service, so one is needed before anything is replaced.
bool checkAddressNeeded(const std::map<std::string, FleetState> &fleets, const std::vector<ProxyView> &proxies,
                        const FleetDefaults &defaults);// The successor is ready and verified: it takes the place, the old member is removed.
// replacesRefusals: the fleet replaces a refused member instead of waiting, so it may swap one.
bool promote(FleetState &state, const std::set<std::string> &ready, Tick at, bool replacesRefusals = false);
const Member *successorOf(const FleetState &state, const std::string &memberId);
bool allowanceLeft(const FleetState &state, const Recovery &recovery, Tick at);
// {code, member} when a successor was refused for the same reason as the member it replaced:
// the fleet stops there and the operator has to act. null otherwise.
J refusalStop(const FleetState &state, const Recovery &recovery, Tick at);
} // namespace anydrip
