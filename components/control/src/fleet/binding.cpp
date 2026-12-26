#include "anydrip/control/fleet/binding.hpp"

namespace anydrip {
namespace {
using Views = std::map<std::string, const ProxyView *>;

bool protocolAllowed(const Fleet &fleet, const std::string &protocol) {
    return fleet.protocols.empty() ||
           std::find(fleet.protocols.begin(), fleet.protocols.end(), protocol) != fleet.protocols.end();
}

// A member that is one unit with its proxy (replace/stop) or refused upstream keeps the
// binding; routing still excludes the proxy. Otherwise a definitely bad proxy is released.
bool keepBinding(const Fleet &fleet, const Member &member, const Views &views, const Recovery &recovery) {
    // A refused identity keeps its proxy unless the fleet explicitly replaces refusals.
    if (member.health.frozen() && !recovery.replacesRefusals())
        return true;
    if (member.established() && recovery.onFailure != "rebind-proxy")
        return true;
    const auto found = views.find(member.proxy);
    if (found == views.end() || !protocolAllowed(fleet, found->second->protocol))
        return false;
    const auto state = found->second->state;
    if (state == ProxyState::Blocked || state == ProxyState::Unadmitted || state == ProxyState::Excluded)
        return false;
    return retained(state);
}
} // namespace

int proxyNeed(const std::map<std::string, FleetState> &fleets) {
    int need = 0;
    for (const auto &[_, state] : fleets) {
        if (state.removing || state.fleet.direct())
            continue;
        if (state.fleet.enabled)
            need += state.activeMembers();
        else // a paused fleet keeps what it holds; that supply is not free for others
            need += int(std::count_if(state.members.begin(), state.members.end(),
                                      [](const Member &m) { return m.active() && !m.proxy.empty(); }));
    }
    return need;
}

bool bindProxies(std::map<std::string, FleetState> &fleets, const std::vector<ProxyView> &proxies,
                 const FleetDefaults &defaults) {
    Views views;
    for (const auto &view : proxies)
        views[view.url] = &view;
    bool changed = false;
    std::set<std::string> exclusive;
    std::map<std::string, int> shared;
    auto drop = [&](Member &m) {
        m.proxy.clear();
        changed = true;
    };
    // Existing bindings first: exclusive ones, then shared ones.
    for (const bool wantExclusive : {true, false})
        for (auto &[_, state] : fleets)
            for (auto &member : state.members) {
                if (state.fleet.exclusive() != wantExclusive || member.proxy.empty())
                    continue;
                if (state.fleet.direct() || member.retiring ||
                    !keepBinding(state.fleet, member, views, state.fleet.recovery(defaults)))
                    drop(member);
                else if (state.fleet.exclusive()) {
                    if (!exclusive.insert(member.proxy).second)
                        drop(member);
                } else if (exclusive.contains(member.proxy))
                    drop(member);
                else if (!state.fleet.perRequest())
                    ++shared[member.proxy];
            }
    for (const bool wantExclusive : {true, false})
        for (auto &[_, state] : fleets) {
            const auto &fleet = state.fleet;
            if (fleet.exclusive() != wantExclusive || fleet.direct() || fleet.perRequest() || !fleet.enabled ||
                state.removing)
                continue;
            for (auto &member : state.members) {
                if (member.retiring || !member.proxy.empty() || member.health.frozen())
                    continue;
                const ProxyView *best = nullptr;
                for (const auto &view : proxies) {
                    if (!bindable(view.state) || !protocolAllowed(fleet, view.protocol) ||
                        view.url == member.avoid || exclusive.contains(view.url) ||
                        (fleet.exclusive() && shared.contains(view.url)))
                        continue;
                    if (!best || shared[view.url] < shared[best->url])
                        best = &view;
                    if (fleet.exclusive())
                        break;
                }
                if (!best)
                    continue;
                member.proxy = best->url;
                member.avoid.clear();
                changed = true;
                if (fleet.exclusive())
                    exclusive.insert(best->url);
                else
                    ++shared[best->url];
            }
        }
    return changed;
}

std::vector<std::string> routesFor(const std::map<std::string, FleetState> &fleets, const FleetState &state,
                                   const Member &member, const std::vector<ProxyView> &proxies) {
    const auto &fleet = state.fleet;
    std::vector<std::string> routes;
    if (fleet.direct())
        return routes;
    if (!fleet.perRequest()) {
        // Only the bound proxy: moving a binding is the reconciler's decision, not the tunnel's.
        for (const auto &view : proxies)
            if (view.url == member.proxy && retained(view.state))
                routes.push_back(view.url);
        return routes;
    }
    std::set<std::string> taken;
    for (const auto &[_, other] : fleets)
        if (other.fleet.exclusive())
            for (const auto &m : other.members)
                taken.insert(m.proxy);
    for (const auto &view : proxies)
        if (bindable(view.state) && !taken.contains(view.url) && protocolAllowed(fleet, view.protocol))
            routes.push_back(view.url);
    return routes;
}
} // namespace anydrip
