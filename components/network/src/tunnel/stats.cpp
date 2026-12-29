#include "state.hpp"

namespace anydrip {
J ProxyRelay::State::stats() {
    int active = 0, connecting = 0, ready = 0, pending = 0, wantedTotal = 0, deficit = 0;
    for (const auto &[id, s] : sessions)
        active += s->established;
    TunnelCounts counts;
    counts.byDestination.reserve(destinations.size());
    for (const auto &[id, t] : tunnels) {
        if (!t->ready)
            ++connecting;
        if (t->session)
            continue;
        ++counts.standby;
        auto &entry = counts.byDestination[t->destination];
        if (t->ready) {
            ++ready;
            ++entry.ready;
        } else {
            ++pending;
            ++entry.pending;
        }
    }
    const Tick t = now();
    J pools = J::array();
    for (const auto &[key, d] : destinations) {
        const int wanted = desired(d, t);
        const auto entry = counts.byDestination.find(key);
        const int have = entry == counts.byDestination.end() ? 0 : entry->second.ready;
        const int opening = entry == counts.byDestination.end() ? 0 : entry->second.pending;
        const int missing = std::max(0, wanted - have - opening);
        wantedTotal += wanted;
        deficit += missing;
        pools.push_back({{"scope", d.lease.scope}, {"generation", d.lease.generation},
            {"fleet", d.lease.fleet}, {"provider", d.lease.provider}, {"authority", d.authority},
            {"target", wanted}, {"ready", have}, {"pending", opening}, {"deficit", missing},
            {"lastDemandAt", d.lastDemandEpoch}, {"arrivalRate", d.arrival},
            {"setupEwmaMs", d.setupMs == 0 ? J(nullptr) : J(d.setupMs)}});
    }
    const bool resolving = asyncDns();
    const bool opened = metrics.opened > 0;
    return {{"available", resolving && !draining && !stopped},
        {"unavailableReason", draining || stopped ? "shutdown" : resolving ? "" : "asyn_dns_required"},
        {"active", active}, {"pending", sessions.size() - std::size_t(active)}, {"connecting", connecting},
        {"peakSessions", metrics.peakSessions}, {"routeTrips", metrics.routeTrips},
        {"warmHitRate", opened ? J(double(metrics.warmHits) / double(metrics.opened)) : J(nullptr)},
        {"raceWinRate", opened ? J(double(metrics.racedWins) / double(metrics.opened)) : J(nullptr)},
        {"limit", activeLimit()},
        {"limits", {{"active", activeLimit()}, {"listener", listenerLimit}, {"maxAttempts", cfg.maxAttempts},
            {"parallel", cfg.parallel}, {"backupDelayMs", cfg.backupDelayMs}, {"connectMs", cfg.connectMs},
            {"setupBudgetMs", cfg.budgetMs}, {"standbyTotal", cfg.standbyTotal}}},
        {"totals", metrics.totals()}, {"setup", latencyJson(metrics.setup)},
        {"warm", {{"mode", cfg.adaptive ? "adaptive" : "fixed"}, {"ready", ready}, {"pending", pending},
            {"target", wantedTotal}, {"deficit", deficit}, {"capacity", cfg.standbyTotal},
            {"pools", std::move(pools)}}},
        {"routes", routes.rows(std::size_t(cfg.listed))}, {"errors", metrics.errors.json()},
        {"rejections", metrics.rejections.json()}, {"closes", metrics.closes.json()},
        {"retirements", metrics.retirements.json()}};
}
} // namespace anydrip
