#include "anydrip/integrations/combo.hpp"

namespace anydrip {
namespace {
using Kind = RouterAction::Kind;

bool appMember(const J &member, const std::set<std::string> &prefixes) {
    if (!member.is_string())
        return false;
    const auto &ref = member.get_ref<const std::string &>();
    return prefixes.contains(ref.substr(0, ref.find('/')));
}

const J *named(const J &combos, const std::string &name) {
    for (const auto &row : combos)
        if (str(row, "name") == name)
            return &row;
    return nullptr;
}

// Strategy is asserted while a fleet uses the combo and handed back afterwards.
void planStrategy(const ComboWish &wish, ComboLedger &ledger, const RouterSnapshot &seen,
                  std::vector<RouterAction> &actions) {
    const J entry = seen.strategies.value(wish.name, J());
    const bool hasValue = entry.is_object() && entry.contains("fallbackStrategy") &&
                          !entry["fallbackStrategy"].is_null();
    const J current = hasValue ? entry["fallbackStrategy"] : J();
    if (!wish.strategy.empty()) {
        if (!ledger.strategyOwned) {
            ledger.strategyOwned = true;
            ledger.hadEntry = entry.is_object();
            ledger.hadValue = hasValue;
            ledger.originalValue = current;
        }
        ledger.appliedStrategy = wish.strategy;
        if (current != J(wish.strategy))
            actions.push_back({Kind::SetStrategy, wish.name, "", {{"value", wish.strategy}}});
        return;
    }
    // Restore only what is still ours; a value the user changed since stays.
    if (!ledger.strategyOwned || current != J(ledger.appliedStrategy))
        return;
    if (ledger.hadValue) {
        if (current != ledger.originalValue)
            actions.push_back({Kind::SetStrategy, wish.name, "", {{"value", ledger.originalValue}}});
    } else
        actions.push_back({Kind::SetStrategy, wish.name, "", {{"dropEntry", !ledger.hadEntry}}});
}
} // namespace

J ComboLedger::json() const {
    return {{"prefixes", prefixes},           {"created", created},     {"strategyOwned", strategyOwned},
            {"hadEntry", hadEntry},           {"hadValue", hadValue},   {"originalValue", originalValue},
            {"appliedStrategy", appliedStrategy}};
}

ComboLedger ComboLedger::from(const J &stored) {
    ComboLedger ledger;
    for (const auto &prefix : stored.value("prefixes", J::array()))
        ledger.prefixes.insert(prefix.get<std::string>());
    ledger.created = stored.value("created", false);
    ledger.strategyOwned = stored.value("strategyOwned", false);
    ledger.hadEntry = stored.value("hadEntry", false);
    ledger.hadValue = stored.value("hadValue", false);
    ledger.originalValue = stored.value("originalValue", J());
    ledger.appliedStrategy = str(stored, "appliedStrategy");
    return ledger;
}

J mergeMembers(const J &current, const std::vector<std::string> &wanted, const std::set<std::string> &prefixes,
               const std::map<std::string, std::string> &successors) {
    J merged = J::array();
    std::set<std::string> seen;
    const std::set<std::string> targets(wanted.begin(), wanted.end());
    std::set<std::string> present;
    for (const auto &member : current)
        if (member.is_string())
            present.insert(member.get<std::string>());
    for (const auto &member : current) {
        if (!appMember(member, prefixes)) {
            merged.push_back(member);
            continue;
        }
        const auto ref = member.get<std::string>();
        const auto slash = ref.find('/');
        const auto next = successors.find(ref.substr(0, slash));
        if (next != successors.end()) {
            const auto moved = next->second + ref.substr(slash);
            if (targets.contains(moved) && !present.contains(moved) && seen.insert(moved).second)
                merged.push_back(moved);
        } else if (targets.contains(ref) && seen.insert(ref).second)
            merged.push_back(ref);
    }
    for (const auto &ref : wanted)
        if (seen.insert(ref).second)
            merged.push_back(ref);
    return merged;
}

ComboPlan planCombo(const ComboWish &wish, ComboLedger &ledger, const RouterSnapshot &seen) {
    ComboPlan plan;
    ledger.prefixes.insert(wish.prefixes.begin(), wish.prefixes.end());
    const J *combo = named(seen.combos, wish.name);
    if (!combo && wish.members.empty()) {
        if (wish.strategy.empty()) // the combo is gone, hand the strategy entry back
            planStrategy(wish, ledger, seen, plan.actions);
        return plan;
    }
    if (!combo) {
        ledger.created = true;
        plan.actions.push_back({Kind::CreateCombo, wish.name, "", {{"name", wish.name}, {"models", wish.members}}});
    } else {
        const J current = combo->value("models", J::array());
        const J merged = mergeMembers(current, wish.members, ledger.prefixes, wish.successors);
        if (merged.empty() && wish.strategy.empty() && ledger.created)
            plan.actions.push_back({Kind::DeleteCombo, wish.name, str(*combo, "id"), {}});
        else if (merged != current)
            plan.actions.push_back({Kind::UpdateCombo, wish.name, str(*combo, "id"),
                                    {{"name", wish.name}, {"models", merged}}});
    }
    planStrategy(wish, ledger, seen, plan.actions);
    return plan;
}
} // namespace anydrip
