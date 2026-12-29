#include "anydrip/control/fleet/planner.hpp"
#include "anydrip/gateway/opencode.hpp"

namespace anydrip {
namespace {
std::string adminAuthority(std::string bridgeBase) {
    constexpr std::string_view suffix = "/bridge";
    if (bridgeBase.ends_with(suffix))
        bridgeBase.erase(bridgeBase.size() - suffix.size());
    const auto scheme = bridgeBase.find("://");
    if (scheme != std::string::npos)
        bridgeBase.erase(0, scheme + 3);
    return bridgeBase;
}

// One provider per fleet: node name and prefix are the fleet name, the connection points at the
// fleet's bridge and carries the fleet's own relay credential. A built-in provider (9Router's
// opencode) needs no node or connection: its proxy pool points at the fleet's CONNECT relay.
ManagedResource resourceFor(const FleetState &state, const std::string &bridgeBase) {
    const auto &fleet = state.fleet;
    ManagedResource resource;
    resource.owner = fleet.id;
    resource.name = fleet.name;
    resource.prefix = fleet.name;
    resource.kind = fleet.kind;
    resource.apiType = fleet.apiType;
    resource.baseUrl = bridgeBase + "/" + fleet.id + "/v1";
    resource.nodeId = state.nodeId;
    resource.connectionId = state.connectionId;
    resource.active = fleet.enabled;
    if (opencodeFree(fleet.baseUrl, fleet.noAuth())) {
        resource.native = true;
        resource.provider = "opencode";
        resource.proxyUrl = "http://fleet-" + fleet.id + ":" + state.credential + "@" + adminAuthority(bridgeBase);
        resource.proxyPoolId = state.proxyPoolId;
    }
    return resource;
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
        const bool exists = wanted.native ? !resources.proxyPoolId.empty() : !resources.nodeId.empty();
        if (resources.foreignBinding && !exists)
            plan.foreign.insert(id);
        plan.observed[id] = {resources.nodeId, resources.connectionId};
        if (wanted.native)
            plan.proxyPools[id] = resources.proxyPoolId;
        // New resources need a member key and a way out; existing ones are always kept in shape.
        // A built-in provider's pool is created at once so 9Router never falls back to a direct
        // call while the fleet is still gathering proxies; the relay refuses until a member is up.
        const bool mayCreate = state.fleet.enabled && input.keyPresent.contains(id) &&
                               (wanted.native || input.routable.contains(id));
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
        const bool left = a.kind == Kind::DeleteConnection || a.kind == Kind::DeleteNode ||
                          a.kind == Kind::DeleteProxyPool;
        const bool right = b.kind == Kind::DeleteConnection || b.kind == Kind::DeleteNode ||
                           b.kind == Kind::DeleteProxyPool;
        return !left && right;
    });
    return plan;
}
} // namespace anydrip
