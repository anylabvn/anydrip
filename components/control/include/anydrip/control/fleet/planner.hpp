#pragma once
#include "anydrip/control/fleet/state.hpp"
#include "anydrip/integrations/resources.hpp"

// Pure planner: desired fleets + observed 9Router -> actions. No I/O.
namespace anydrip {
using Fleets = std::map<std::string, FleetState>;

struct PlanInput {
    const Fleets &fleets;
    const RouterSnapshot &seen;
    std::string bridgeBase;            // http://127.0.0.1:<admin>/bridge
    std::set<std::string> keyPresent;  // fleets with at least one member key variable set
    std::set<std::string> routable;    // fleets with at least one member that has a way out now
    std::set<std::string> staleKey;    // fleets whose relay credential must be written again
};

struct RemotePlan {
    std::vector<RouterAction> actions;
    std::map<std::string, std::pair<std::string, std::string>> observed; // fleet -> node, connection
    std::map<std::string, std::string> proxyPools; // fleet -> proxy pool for a built-in provider
    std::set<std::string> ready;       // fleet provider node and connection are as wanted
    std::set<std::string> provisioned; // fleet provider is in place and the fleet can serve
    std::set<std::string> removed;     // removing fleets with nothing left in 9Router
    std::set<std::string> foreign;     // fleets blocked by someone else's connection
};

RemotePlan planRemote(const PlanInput &input);
} // namespace anydrip
