#pragma once
#include "anydrip/control/fleet/state.hpp"
#include "anydrip/proxy/state.hpp"

// Turns facts into one phase and one reason a person can act on.
namespace anydrip {
struct StatusFacts {
    std::set<std::string> keyPresent, routable; // member ids
    std::set<std::string> provisioned, foreign; // fleet ids
    Recovery recovery;
    int routerStatus = -1;   // last failed call: 0 unreachable, else HTTP status; -1 fine
    std::string routerError; // last rejected write
    std::string providerBaseUrl; // the fleet's bridge URL registered in 9Router
    bool probeConfigured = true, hasSources = true, hasCandidates = true;
    Admission admission = Admission::TrustedSources;
    Tick nextAttemptAt = 0;
};

J fleetStatus(const FleetState &state, const StatusFacts &facts, Tick at);
} // namespace anydrip
