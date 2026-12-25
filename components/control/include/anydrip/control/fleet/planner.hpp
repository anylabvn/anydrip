#pragma once
#include "anydrip/control/fleet/state.hpp"
#include "anydrip/integrations/combo.hpp"

// Pure planner: desired fleets + observed 9Router -> actions. No I/O.
namespace anydrip {
using Fleets = std::map<std::string, FleetState>;
using Ledgers = std::map<std::string, ComboLedger>;

struct PlanInput {
    const Fleets &fleets;
    const RouterSnapshot &seen;
    std::string bridgeBase;            // http://127.0.0.1:<admin>/bridge
    std::set<std::string> keyPresent;  // members whose key variable is set
    std::set<std::string> routable;    // members that have a way out right now
    std::set<std::string> staleKey;    // members whose credential must be written again
    std::set<std::string> suspended;   // broken members that leave rotation
};

struct RemotePlan {
    std::vector<RouterAction> actions;
    std::map<std::string, std::pair<std::string, std::string>> observed; // member -> node, connection
    std::set<std::string> ready;       // node and connection are as wanted
    std::set<std::string> provisioned; // member resources and combo entries are in place
    std::set<std::string> removed;     // retiring members with nothing left in 9Router
    std::set<std::string> foreign;     // retiring members blocked by someone else's connection
    std::set<std::string> releasedCombos;
};

RemotePlan planRemote(const PlanInput &input, Ledgers &ledgers);
std::vector<std::string> memberRefs(const Fleet &fleet, const Member &member);
} // namespace anydrip
