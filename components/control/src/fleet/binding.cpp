#include "anydrip/control/fleet/binding.hpp"
#include <unordered_map>
#include <unordered_set>

namespace anydrip {
namespace {
// Keys point into the views vector, which outlives the map; no string copy per proxy.
using Views = std::unordered_map<std::string_view, const ProxyView *>;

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

// Address block an exit belongs to: the /24 of an IPv4 address, the /64 of an IPv6 one. The AI
// service flags whole networks, so several members behind one block share the risk of one of them.
std::string subnetKey(const std::string &ip) {
    if (ip.empty())
        return {};
    if (ip.find('.') != std::string::npos) {
        const auto third = ip.find('.', ip.find('.', ip.find('.') + 1) + 1);
        return third == std::string::npos ? ip : ip.substr(0, third);
    }
    std::size_t start = 0;
    for (int group = 0; group < 4; ++group) {
        const auto colon = ip.find(':', start);
        if (colon == std::string::npos)
            return ip; // a shortened form: compare the whole address instead of guessing
        start = colon + 1;
    }
    return ip.substr(0, start - 1);
}

int proxyNeed(const std::map<std::string, FleetState> &fleets) {
    int need = 0;
    for (const auto &[_, state] : fleets) {
        if (state.removing || state.fleet.direct())
            continue;
        if (state.fleet.enabled) // active members, plus standby successors that already hold a proxy
            need += int(std::count_if(state.members.begin(), state.members.end(), [](const Member &m) {
                return !m.retiring && (!m.standby || !m.proxy.empty());
            }));
        else // a paused fleet keeps what it holds; that supply is not free for others
            need += int(std::count_if(state.members.begin(), state.members.end(),
                                      [](const Member &m) { return !m.retiring && !m.proxy.empty(); }));
    }
    return need;
}

bool bindProxies(std::map<std::string, FleetState> &fleets, const std::vector<ProxyView> &proxies,
                 const FleetDefaults &defaults) {
    std::unordered_set<std::string_view> bound;
    bool needsBinding = false;
    for (const auto &[_, state] : fleets)
        for (const auto &member : state.members) {
            if (!member.proxy.empty())
                bound.insert(member.proxy);
            else if (!state.fleet.direct() && !state.fleet.perRequest() && state.fleet.enabled &&
                     !state.removing && !member.retiring && !member.health.frozen())
                needsBinding = true;
        }
    Views views;
    views.reserve(bound.size());
    if (!bound.empty())
        for (const auto &view : proxies)
            if (bound.contains(view.url))
                views[view.url] = &view;
    bool changed = false;
    std::set<std::string> exclusive;
    std::map<std::string, int> shared;
    // Two members behind one exit address share its quota bucket and one network block risks a
    // shared flag, so a bound exit and a full subnet are not handed out again.
    std::set<std::string> takenExits;
    std::map<std::string, int> subnetCount;
    for (const auto &[url, view] : views)
        if (!view->exitIp.empty()) {
            takenExits.insert(view->exitIp);
            ++subnetCount[subnetKey(view->exitIp)];
        }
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
    if (!needsBinding)
        for (const auto &[_, state] : fleets)
            for (const auto &member : state.members)
                if (member.proxy.empty() && !state.fleet.direct() && !state.fleet.perRequest() &&
                    state.fleet.enabled && !state.removing && !member.retiring && !member.health.frozen()) {
                    needsBinding = true;
                    break;
                }
    if (needsBinding) {
        std::vector<const ProxyView *> bindableViews;
        bindableViews.reserve(proxies.size());
        for (const auto &view : proxies)
            if (bindable(view.state))
                bindableViews.push_back(&view);
        for (const bool wantExclusive : {true, false})
            for (auto &[_, state] : fleets) {
                const auto &fleet = state.fleet;
                if (fleet.exclusive() != wantExclusive || fleet.direct() || fleet.perRequest() || !fleet.enabled ||
                    state.removing)
                    continue;
                for (auto &member : state.members) {
                    if (member.retiring || !member.proxy.empty() || member.health.frozen())
                        continue;
                    // A proxy the AI service already answered through (the quota pool) is worth
                    // more than one that only reaches the internet, so it wins the binding.
                    const ProxyView *best = nullptr, *quotaBest = nullptr;
                    int bestLoad = 0, quotaLoad = 0;
                    for (const auto *view : bindableViews) {
                        if (!protocolAllowed(fleet, view->protocol) ||
                            view->url == member.avoid || exclusive.contains(view->url) ||
                            (fleet.exclusive() && shared.contains(view->url)))
                            continue;
                        if (!view->exitIp.empty() &&
                            (takenExits.contains(view->exitIp) ||
                             (defaults.subnetCap > 0 &&
                              subnetCount[subnetKey(view->exitIp)] >= defaults.subnetCap)))
                            continue;
                        const auto load = shared.find(view->url);
                        const int uses = load == shared.end() ? 0 : load->second;
                        if (!best || uses < bestLoad) {
                            best = view;
                            bestLoad = uses;
                        }
                        if (view->quota && (!quotaBest || uses < quotaLoad)) {
                            quotaBest = view;
                            quotaLoad = uses;
                        }
                        if (fleet.exclusive() && quotaBest)
                            break;
                    }
                    if (quotaBest)
                        best = quotaBest;
                    if (!best)
                        continue;
                    member.proxy = best->url;
                    member.avoid.clear();
                    changed = true;
                    if (!best->exitIp.empty()) {
                        takenExits.insert(best->exitIp);
                        ++subnetCount[subnetKey(best->exitIp)];
                    }
                    if (fleet.exclusive())
                        exclusive.insert(best->url);
                    else
                        ++shared[best->url];
                }
            }
    }
    return changed;
}

std::vector<std::string> routesFor(const std::map<std::string, FleetState> &fleets, const FleetState &state,
                                   const Member &member, const std::vector<ProxyView> &proxies,
                                   const std::map<std::string, const ProxyView *> *index) {
    const auto &fleet = state.fleet;
    std::vector<std::string> routes;
    if (fleet.direct())
        return routes;
    if (!fleet.perRequest()) {
        // Only the bound proxy: moving a binding is the reconciler's decision, not the tunnel's.
        if (index) {
            if (const auto found = index->find(member.proxy);
                found != index->end() && retained(found->second->state) &&
                protocolAllowed(fleet, found->second->protocol))
                routes.push_back(found->second->url);
            return routes;
        }
        for (const auto &view : proxies)
            if (view.url == member.proxy && retained(view.state) && protocolAllowed(fleet, view.protocol))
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

std::map<std::string, std::vector<std::string>> allRoutes(const std::map<std::string, FleetState> &fleets,
                                                          const std::vector<ProxyView> &proxies) {
    std::map<std::string, std::vector<std::string>> result;
    std::unordered_set<std::string_view> bound;
    for (const auto &[_, state] : fleets)
        for (const auto &member : state.members)
            if (!member.proxy.empty())
                bound.insert(member.proxy);
    std::unordered_map<std::string_view, const ProxyView *> byUrl;
    byUrl.reserve(bound.size());
    if (!bound.empty())
        for (const auto &view : proxies)
            if (bound.contains(view.url))
                byUrl[view.url] = &view;
    std::set<std::string> taken;
    for (const auto &[_, other] : fleets)
        if (other.fleet.exclusive())
            for (const auto &m : other.members)
                taken.insert(m.proxy);
    std::map<std::string, std::vector<std::string>> shared; // per-request fleets share one list
    for (const auto &[_, state] : fleets) {
        const auto &fleet = state.fleet;
        if (fleet.direct())
            continue;
        if (fleet.perRequest()) {
            auto [it, inserted] = shared.try_emplace(fleet.id);
            if (inserted)
                for (const auto &view : proxies)
                    if (bindable(view.state) && !taken.contains(view.url) && protocolAllowed(fleet, view.protocol))
                        it->second.push_back(view.url);
            for (const auto &member : state.members)
                result[member.id] = it->second;
            continue;
        }
        for (const auto &member : state.members) {
            auto &routes = result[member.id];
            const auto found = byUrl.find(member.proxy);
            if (found != byUrl.end() && retained(found->second->state) &&
                protocolAllowed(fleet, found->second->protocol))
                routes.push_back(member.proxy);
        }
    }
    return result;
}
} // namespace anydrip
