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
    if (desired(d) > readyCount(key) + pendingCount(key) && standbyCount() < cfg.standbyTotal &&
        pendingCount(key) < cfg.parallel) {
        auto candidates = routes.ranked(d.lease, d.authority, nullptr);
        while (!started && !candidates.empty()) {
            // Prefer endpoint diversity among idle paths, then the ranking order.
            auto best = candidates.begin();
            int minimum = -1;
            for (auto proxy = candidates.begin(); proxy != candidates.end(); ++proxy) {
                int used = 0;
                for (const auto &[id, t] : tunnels)
                    used += !t->session && t->destination == key && t->claim.proxy == *proxy;
                if (minimum < 0 || used < minimum) {
                    minimum = used;
                    best = proxy;
                }
            }
            started = bool(open(d.lease, *best, d.authority, key, 0, std::min(cfg.connectMs, cfg.budgetMs)));
            if (started)
                ++metrics.refilled;
            else
                candidates.erase(best);
        }
    }
    d.nextRefill = now() + (started ? cfg.refillMs : cfg.retryMs);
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
    if (d == destinations.end() || !desired(d->second) || standbyCount() > cfg.standbyTotal ||
        readyCount(t->destination) + pendingCount(t->destination) > desired(d->second))
        return closeTunnel(t->id, "above_target");
    t->session = 0;
    t->lease.request.clear();
    if (!cleanWarm(t))
        return retireDead(t);
    waitTunnel(t, true, false);
    armController();
}
} // namespace anydrip
