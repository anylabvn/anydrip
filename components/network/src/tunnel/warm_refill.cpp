#include "state.hpp"

namespace anydrip {
void ProxyRelay::State::refill(const std::string &key) {
    const auto it = destinations.find(key);
    if (it == destinations.end() || !resolve || draining || stopped || it->second.resolving)
        return;
    auto &d = it->second;
    // Do not spin Resolve while every permitted route is cooling down or reserved.
    if (routes.ranked(d.lease, d.authority, nullptr).empty() && d.nextValidation > now()) {
        Tick wake = d.lastDemand + Tick(cfg.standbyIdleSec) * 1000;
        bool cooling = false;
        for (const auto &proxy : d.lease.routes)
            if (const auto blocked = routes.blockedUntil(proxy, d.authority); blocked > now()) {
                cooling = true;
                wake = std::min(wake, blocked);
            }
        if (!cooling)
            wake = std::min(wake, now() + cfg.retryMs);
        d.nextRefill = std::max(now() + cfg.refillMs, wake);
        return;
    }
    d.resolving = true;
    d.resolveAt = now();
    const auto revision = d.revision = ++sequence;
    resolve(d.authorization, d.authority, [weak = weak_from_this(), key, revision](RouteLease lease) {
        if (auto self = weak.lock(); self && !self->draining && !self->stopped)
            self->refillResolved(key, revision, std::move(lease));
    });
}

void ProxyRelay::State::refillResolved(const std::string &key, std::uint64_t revision, RouteLease lease) {
    const auto it = destinations.find(key);
    if (it == destinations.end() || it->second.revision != revision || draining || stopped)
        return;
    auto &d = it->second;
    d.resolving = false;
    d.nextValidation = now() + cfg.checkMs;
    if (!accept(lease) || lease.scope != d.lease.scope || lease.generation != d.lease.generation) {
        d.lastDemand = now() - Tick(cfg.standbyIdleSec) * 1000;
        return reconcile();
    }
    lease.request.clear();
    lease.trace.clear();
    d.lease = std::move(lease);
    std::vector<std::uint64_t> revoked;
    for (auto &[id, t] : tunnels) {
        if (t->session || t->destination != key)
            continue;
        if (!routes.allowed(d.lease, t->claim.proxy))
            revoked.push_back(id);
        else {
            routes.setExclusive(t->claim, d.lease.exclusive);
            t->lease = d.lease;
        }
    }
    for (const auto id : revoked)
        closeTunnel(id, "ineligible");
    bool started = false;
    auto counts = countTunnels();
    auto &entry = counts.byDestination[key];
    // Fill the whole deficit the target asks for in one resolve, up to the parallel dial limit.
    while (desired(d) > entry.ready + entry.pending && counts.standby < cfg.standbyTotal &&
           entry.pending < cfg.parallel) {
        auto candidates = routes.ranked(d.lease, d.authority, nullptr);
        bool opened = false;
        std::unordered_map<std::string, int> used;
        for (const auto &[id, t] : tunnels)
            if (!t->session && t->destination == key)
                ++used[t->claim.proxy];
        while (!opened && !candidates.empty()) {
            // Prefer endpoint diversity among idle paths, then the ranking order.
            auto best = candidates.begin();
            int minimum = -1;
            for (auto proxy = candidates.begin(); proxy != candidates.end(); ++proxy) {
                const auto it = used.find(*proxy);
                const int count = it == used.end() ? 0 : it->second;
                if (minimum < 0 || count < minimum) {
                    minimum = count;
                    best = proxy;
                }
            }
            opened = bool(open(d.lease, *best, d.authority, key, 0, std::min(cfg.connectMs, cfg.budgetMs)));
            if (opened) {
                started = true;
                ++metrics.refilled;
                ++entry.pending;
                ++counts.standby;
                ++used[*best];
            } else
                candidates.erase(best);
        }
        if (!opened)
            break;
    }
    // A target waiting only for its pending dials or the global cap keeps the refill pace;
    // only a lack of usable routes waits the retry interval.
    const bool waiting = desired(d) > entry.ready + entry.pending &&
                         (entry.pending >= cfg.parallel || counts.standby >= cfg.standbyTotal);
    d.nextRefill = now() + (started || waiting ? cfg.refillMs : cfg.retryMs);
    reconcile();
}

void ProxyRelay::State::validateWarm(const std::shared_ptr<Tunnel> &t) {
    if (draining || stopped)
        return closeTunnel(t->id, "shutdown");
    const auto d = destinations.find(t->destination);
    if (d == destinations.end() || !resolve || !desired(d->second))
        return closeTunnel(t->id, "inactive");
    if (!routes.allowed(d->second.lease, t->claim.proxy))
        return closeTunnel(t->id, "ineligible");
    if (t->validating)
        return;
    t->validating = true;
    resolve(d->second.authorization, t->authority,
            [weak = weak_from_this(), id = t->id, config = configuration](RouteLease lease) {
                auto self = weak.lock();
                if (!self || self->draining || self->stopped)
                    return;
                const auto it = self->tunnels.find(id);
                if (it == self->tunnels.end() || it->second->session)
                    return;
                const auto t = it->second;
                t->validating = false;
                if (config != self->configuration)
                    return self->validateWarm(t);
                if (!self->accept(lease) || lease.scope != t->claim.scope ||
                    lease.generation != t->lease.generation || !self->routes.allowed(lease, t->claim.proxy)) {
                    self->closeTunnel(id, "lease_changed");
                    return self->reconcile();
                }
                self->routes.setExclusive(t->claim, lease.exclusive);
                lease.request.clear();
                lease.trace.clear();
                t->lease = std::move(lease);
                self->commitWarm(t);
            });
}

void ProxyRelay::State::commitWarm(const std::shared_ptr<Tunnel> &t) {
    if (draining || stopped)
        return closeTunnel(t->id, "shutdown");
    const auto d = destinations.find(t->destination);
    if (d == destinations.end())
        return closeTunnel(t->id, "above_target");
    const Tick t0 = now();
    const int wanted = desired(d->second, t0);
    const auto before = countTunnels();
    const auto entry = before.byDestination.find(t->destination);
    const int readyBefore = entry == before.byDestination.end() ? 0 : entry->second.ready;
    const int pendingBefore = entry == before.byDestination.end() ? 0 : entry->second.pending;
    if (!wanted || before.standby > cfg.standbyTotal || readyBefore + pendingBefore > wanted)
        return closeTunnel(t->id, "above_target");
    t->session = 0;
    t->lease.request.clear();
    if (!cleanWarm(t))
        return retireDead(t);
    waitTunnel(t, true, false);
    if (desired(d->second, now()) > readyBefore + pendingBefore && pendingBefore < cfg.parallel &&
        before.standby < cfg.standbyTotal) {
        // The pool is still short after a dial finished: start the next opening now instead of
        // waiting out the refill pause.
        d->second.nextRefill = 0;
        reconcile();
        return;
    }
    armController();
}
} // namespace anydrip
