#include "state.hpp"

namespace anydrip {
J ProxyRelay::State::stats() {
    int active = 0, connecting = 0, ready = 0, pending = 0, wantedTotal = 0, deficit = 0;
    for (const auto &[id, s] : sessions)
        active += s->established;
    for (const auto &[id, t] : tunnels) {
        if (!t->ready) {
            ++connecting;
            pending += !t->session;
        } else
            ready += !t->session;
    }
    J pools = J::array();
    for (const auto &[key, d] : destinations) {
        const int wanted = desired(d), have = readyCount(key), opening = pendingCount(key);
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
    return {{"available", resolving && !draining && !stopped},
        {"unavailableReason", draining || stopped ? "shutdown" : resolving ? "" : "asyn_dns_required"},
        {"active", active}, {"pending", sessions.size() - std::size_t(active)}, {"connecting", connecting},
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
