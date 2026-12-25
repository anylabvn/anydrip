#include "anydrip/control/fleet/planner.hpp"

namespace anydrip {
namespace {
struct Planned {
    const FleetState *state;
    const Member *member;
    bool connected; // node and connection observed
    bool settled;   // nothing left to write for them
};

ManagedResource resourceFor(const FleetState &state, const Member &member, const std::string &bridgeBase) {
    const auto &fleet = state.fleet;
    return {member.id,   member.resource, member.prefix, fleet.kind, fleet.apiType,
            bridgeBase + "/" + member.id + "/v1", member.nodeId, member.connectionId, fleet.enabled};
}

bool comboReferences(const RouterSnapshot &seen, const std::string &prefix) {
    for (const auto &combo : seen.combos)
        for (const auto &model : combo.value("models", J::array()))
            if (model.is_string() && model.get<std::string>().starts_with(prefix + "/"))
                return true;
    return false;
}

// One wish per combo name: every fleet using it plus every combo the app still has entries in.
std::map<std::string, ComboWish> wishes(const PlanInput &input, const std::vector<Planned> &members,
                                        const Ledgers &ledgers) {
    std::map<std::string, ComboWish> result;
    for (const auto &[name, _] : ledgers)
        result[name].name = name;
    for (const auto &[_, state] : input.fleets) {
        auto &wish = result[state.fleet.combo];
        wish.name = state.fleet.combo;
        if (!state.removing) // a paused fleet keeps its combo, only its members leave
            wish.strategy = state.fleet.strategy;
        for (const auto &member : state.members) {
            wish.prefixes.insert(member.prefix);
            for (const auto &old : state.members)
                if (old.retiring && !member.standby && member.replaces == old.id)
                    wish.successors[old.prefix] = member.prefix;
        }
    }
    for (const auto &planned : members) {
        const auto &fleet = planned.state->fleet;
        if (!planned.connected || !fleet.enabled || !planned.member->active() ||
            input.suspended.contains(planned.member->id))
            continue;
        auto &wish = result[fleet.combo];
        for (const auto &ref : memberRefs(fleet, *planned.member))
            wish.members.push_back(ref);
    }
    return result;
}
} // namespace

std::vector<std::string> memberRefs(const Fleet &fleet, const Member &member) {
    std::vector<std::string> refs;
    for (const auto &model : fleet.models)
        refs.push_back(member.prefix + "/" + model);
    return refs;
}

RemotePlan planRemote(const PlanInput &input, Ledgers &ledgers) {
    RemotePlan plan;
    std::vector<Planned> live;
    std::vector<std::pair<const FleetState *, const Member *>> retiring;
    for (const auto &[_, state] : input.fleets)
        for (const auto &member : state.members) {
            if (member.retiring) {
                retiring.push_back({&state, &member});
                continue;
            }
            auto wanted = resourceFor(state, member, input.bridgeBase);
            const auto resources = planResource(wanted, input.seen, input.staleKey.contains(member.id));
            const bool exists = !resources.nodeId.empty();
            if (resources.foreignBinding && !exists)
                plan.foreign.insert(member.id);
            plan.observed[member.id] = {resources.nodeId, resources.connectionId};
            // New resources need a key and a way out; existing ones are always kept in shape.
            const bool mayCreate = state.fleet.enabled && input.keyPresent.contains(member.id) &&
                                   input.routable.contains(member.id);
            if (exists || mayCreate)
                for (const auto &action : resources.actions)
                    if (input.keyPresent.contains(member.id) || action.kind != RouterAction::Kind::CreateConnection)
                        plan.actions.push_back(action);
            live.push_back({&state, &member, exists && !resources.connectionId.empty(), resources.inSync()});
        }
    std::set<std::string> pendingCombos;
    for (auto &[name, wish] : wishes(input, live, ledgers)) {
        auto &ledger = ledgers[name];
        const auto combo = planCombo(wish, ledger, input.seen);
        if (!combo.inSync())
            pendingCombos.insert(name);
        plan.actions.insert(plan.actions.end(), combo.actions.begin(), combo.actions.end());
        const bool used = std::any_of(input.fleets.begin(), input.fleets.end(), [&](const auto &entry) {
            return !entry.second.removing && entry.second.fleet.combo == name;
        });
        if (!used && combo.inSync())
            plan.releasedCombos.insert(name);
    }
    for (const auto &[state, member] : retiring) {
        // Combo entries go first, so 9Router never routes to a deleted provider.
        if (comboReferences(input.seen, member->prefix))
            continue;
        const auto removal = planRemoval(resourceFor(*state, *member, input.bridgeBase), input.seen);
        plan.actions.insert(plan.actions.end(), removal.actions.begin(), removal.actions.end());
        if (removal.gone())
            plan.removed.insert(member->id);
        else if (removal.foreignBinding)
            plan.foreign.insert(member->id);
    }
    // Combo writes must precede deletions, so no entry ever points at a deleted provider.
    auto rank = [](const RouterAction &action) {
        using Kind = RouterAction::Kind;
        if (action.kind == Kind::DeleteConnection || action.kind == Kind::DeleteNode)
            return 2;
        return action.combo() ? 1 : 0;
    };
    std::stable_sort(plan.actions.begin(), plan.actions.end(),
                     [&](const RouterAction &a, const RouterAction &b) { return rank(a) < rank(b); });
    for (const auto &planned : live)
        if (planned.settled)
            plan.ready.insert(planned.member->id);
    for (const auto &planned : live)
        if (planned.settled && planned.member->active() && !pendingCombos.contains(planned.state->fleet.combo))
            plan.provisioned.insert(planned.member->id);
    return plan;
}
} // namespace anydrip
