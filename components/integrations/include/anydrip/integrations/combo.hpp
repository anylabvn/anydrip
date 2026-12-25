#pragma once
#include "anydrip/integrations/resources.hpp"

// Combo membership and strategy. Members the app does not own keep their order.
namespace anydrip {
struct ComboWish {
    std::string name, strategy;          // empty strategy: no fleet uses the combo any more
    std::vector<std::string> members;    // wanted app references "prefix/model", in order
    std::set<std::string> prefixes;      // every app prefix that may appear in the combo
    std::map<std::string, std::string> successors; // old prefix -> prefix taking its position
};

// Persisted before any write so a restart still knows what belongs to the app.
struct ComboLedger {
    std::set<std::string> prefixes;
    bool created = false;        // the app created the combo
    bool strategyOwned = false;
    bool hadEntry = false, hadValue = false;
    J originalValue;
    std::string appliedStrategy; // last value the app asked for
    J json() const;
    static ComboLedger from(const J &stored);
};

struct ComboPlan {
    std::vector<RouterAction> actions;
    bool inSync() const { return actions.empty(); }
};

J mergeMembers(const J &current, const std::vector<std::string> &wanted, const std::set<std::string> &prefixes,
               const std::map<std::string, std::string> &successors = {});
// Updates the ledger with the ownership the actions are about to create.
ComboPlan planCombo(const ComboWish &wish, ComboLedger &ledger, const RouterSnapshot &seen);
} // namespace anydrip
