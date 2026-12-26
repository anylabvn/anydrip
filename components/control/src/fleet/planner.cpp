#include "anydrip/control/fleet/planner.hpp"

namespace anydrip {
namespace {
// One provider per fleet: node name and prefix are the fleet name, the connection points at the
// fleet's bridge and carries the fleet's own relay credential.
ManagedResource resourceFor(const FleetState &state, const std::string &bridgeBase) {
    const auto &fleet = state.fleet;
    return {fleet.id, fleet.name, fleet.name, fleet.kind, fleet.apiType,
            bridgeBase + "/" + fleet.id + "/v1", state.nodeId, state.connectionId, fleet.enabled};
}
} // namespace

RemotePlan planRemote(const PlanInput &input) {
    RemotePlan plan;
    for (const auto &[id, state] : input.fleets) {
        if (state.removing) {
            const auto removal = planRemoval(resourceFor(state, input.bridgeBase), input.seen);
            plan.actions.insert(plan.actions.end(), removal.actions.begin(), removal.actions.end());
            if (removal.gone())
                plan.removed.insert(id);
            else if (removal.foreignBinding)
                plan.foreign.insert(id);
            continue;
        }
        const auto wanted = resourceFor(state, input.bridgeBase);
        const auto resources = planResource(wanted, input.seen, input.staleKey.contains(id));
        const bool exists = !resources.nodeId.empty();
        if (resources.foreignBinding && !exists)
            plan.foreign.insert(id);
        plan.observed[id] = {resources.nodeId, resources.connectionId};
        // New resources need a member key and a way out; existing ones are always kept in shape.
        const bool mayCreate = state.fleet.enabled && input.keyPresent.contains(id) && input.routable.contains(id);
        if (exists || mayCreate)
            plan.actions.insert(plan.actions.end(), resources.actions.begin(), resources.actions.end());
        if (resources.inSync()) {
            plan.ready.insert(id);
            if (state.fleet.enabled && state.activeMembers() > 0)
                plan.provisioned.insert(id);
        }
    }
    // Deletions go last, so no update ever races a delete.
    std::stable_sort(plan.actions.begin(), plan.actions.end(), [](const RouterAction &a, const RouterAction &b) {
        using Kind = RouterAction::Kind;
        const bool left = a.kind == Kind::DeleteConnection || a.kind == Kind::DeleteNode;
        const bool right = b.kind == Kind::DeleteConnection || b.kind == Kind::DeleteNode;
        return !left && right;
    });
    return plan;
}
} // namespace anydrip
