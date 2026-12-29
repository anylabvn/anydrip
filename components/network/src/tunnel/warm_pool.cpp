#include "state.hpp"
#include <cmath>
#include <unordered_set>

namespace anydrip {
std::string ProxyRelay::State::destinationKey(const RouteLease &lease, const std::string &authority) {
    return lease.scope + "\n" + lease.generation + "\n" + authority;
}

int ProxyRelay::State::desired(const Destination &d, Tick t) const {
    const Tick window = Tick(cfg.standbyIdleSec) * 1000;
    if (draining || !cfg.standbyMin || !cfg.standbyTotal || t - d.lastDemand >= window)
        return 0;
    if (!cfg.adaptive)
        return cfg.standbyMin;
    const double age = double(std::max<Tick>(0, t - d.lastDemand)) / double(window);
    const double rate = d.arrival * std::exp(-age);
    const double setup = d.setupMs > 0 ? d.setupMs : std::min(cfg.connectMs, cfg.budgetMs);
    return std::clamp(cfg.standbyMin + int(std::ceil(rate * setup / 1000.0)), cfg.standbyMin, cfg.standbyMax);
}

int ProxyRelay::State::desired(const Destination &d) const { return desired(d, now()); }

ProxyRelay::State::TunnelCounts ProxyRelay::State::countTunnels() const {
    TunnelCounts counts;
    counts.byDestination.reserve(destinations.size());
    for (const auto &[id, t] : tunnels) {
        if (t->session)
            continue;
        ++counts.standby;
        auto &entry = counts.byDestination[t->destination];
        if (t->ready)
            ++entry.ready;
        else
            ++entry.pending;
    }
    return counts;
}

int ProxyRelay::State::readyCount(const std::string &key) const {
    int count = 0;
    for (const auto &[id, t] : tunnels)
        count += !t->session && t->ready && t->destination == key;
    return count;
}

int ProxyRelay::State::pendingCount(const std::string &key) const {
    int count = 0;
    for (const auto &[id, t] : tunnels)
        count += !t->session && !t->ready && t->destination == key;
    return count;
}

int ProxyRelay::State::standbyCount() const {
    int count = 0;
    for (const auto &[id, t] : tunnels)
        count += !t->session;
    return count;
}

void ProxyRelay::State::demand(const std::shared_ptr<Session> &s) {
    s->destination = destinationKey(s->lease, s->authority);
    if (draining)
        return;
    const Tick t = now();
    // Bounded history; an evicted or inactive entry no longer keeps credentials alive.
    if (!destinations.contains(s->destination) && destinations.size() >= std::size_t(cfg.destinationHistory)) {
        const auto counts = countTunnels();
        auto oldest = destinations.end();
        for (auto it = destinations.begin(); it != destinations.end(); ++it)
            if (!counts.held(it->first) && !it->second.resolving &&
                (oldest == destinations.end() || it->second.lastDemand < oldest->second.lastDemand))
                oldest = it;
        if (oldest == destinations.end())
            return;
        destinations.erase(oldest);
    }
    auto &d = destinations[s->destination];
    if (d.lastDemand) {
        const double rate = 1000.0 / double(std::max<Tick>(1, t - d.lastDemand));
        const double weight = cfg.latencyWeightPercent / 100.0;
        d.arrival = d.arrival == 0 ? rate : d.arrival * (1 - weight) + rate * weight;
    }
    d.key = s->destination;
    d.authority = s->authority;
    d.authorization = s->authorization;
    d.lease = s->lease;
    d.lease.request.clear();
    d.lease.trace.clear();
    d.lastDemand = t;
    d.lastDemandEpoch = epoch();
    d.nextRefill = 0;
    d.nextValidation = t + cfg.checkMs;
    // A new generation retires old idle tunnels immediately; active inference is untouched.
    // Only a generation change for this scope can create stale tunnels, so skip the scan otherwise.
    auto [generation, inserted] = scopeGenerations.try_emplace(s->lease.scope, s->lease.generation);
    if (inserted || generation->second != s->lease.generation) {
        generation->second = s->lease.generation;
        std::vector<std::uint64_t> stale;
        for (const auto &[id, tunnel] : tunnels)
            if (!tunnel->session && tunnel->claim.scope == s->lease.scope &&
                tunnel->lease.generation != s->lease.generation)
                stale.push_back(id);
        for (const auto id : stale)
            closeTunnel(id, "generation");
    }
    const int wanted = desired(d, t);
    if (wanted <= 0)
        return;
    int held = 0, standby = 0;
    for (const auto &[id, tunnel] : tunnels) {
        if (tunnel->session)
            continue;
        ++standby;
        if (tunnel->destination == d.key)
            ++held;
    }
    if (wanted > held && standby >= cfg.standbyTotal) {
        const auto counts = countTunnels();
        std::uint64_t donor = 0;
        int donorCount = 0;
        Tick oldest = t + 1;
        for (const auto &[id, tunnel] : tunnels) {
            const auto owner = destinations.find(tunnel->destination);
            if (tunnel->session || tunnel->destination == d.key || owner == destinations.end())
                continue;
            const int count = counts.held(tunnel->destination);
            if (count > donorCount || (count == donorCount && owner->second.lastDemand < oldest)) {
                donor = id;
                donorCount = count;
                oldest = owner->second.lastDemand;
            }
        }
        if (donor)
            closeTunnel(donor, "demand_rebalance");
    }
}

void ProxyRelay::State::armController(const TunnelCounts *counts) {
    if (draining || stopped || controllerArmed)
        return;
    bool standby = false;
    if (!destinations.empty()) {
        const Tick t = now();
        for (const auto &[key, d] : destinations)
            standby |= desired(d, t) || d.resolving || (counts && counts->held(key));
        if (!standby && !counts)
            for (const auto &[id, tunnel] : tunnels)
                if (!tunnel->session && destinations.contains(tunnel->destination)) {
                    standby = true;
                    break;
                }
    }
    if (!standby && routes.empty() && destinations.empty())
        return;
    controllerArmed = true;
    // Only the standby pool needs fine timing; transfer progress is socket-driven.
    controller.expires_after(std::chrono::milliseconds(
        standby ? cfg.controlMs : std::max(cfg.controlMs, cfg.retryMs)));
    controller.async_wait([weak = weak_from_this()](auto ec) {
        if (auto self = weak.lock(); self && !ec && !self->draining && !self->stopped) {
            self->controllerArmed = false;
            self->reconcile();
        }
    });
}

void ProxyRelay::State::reconcile() {
    if (draining || stopped)
        return;
    if (destinations.empty() && tunnels.empty() && routes.empty())
        return;
    const Tick t = now();
    for (auto &[key, d] : destinations)
        if (d.resolving && t - d.resolveAt >= cfg.budgetMs) {
            d.resolving = false;
            d.revision = ++sequence;
            d.nextRefill = d.nextValidation = t + cfg.retryMs;
        }
    std::vector<std::pair<std::uint64_t, const char *>> retired;
    for (const auto &[id, tunnel] : tunnels) {
        if (tunnel->session)
            continue;
        const auto d = destinations.find(tunnel->destination);
        if (d == destinations.end() || !desired(d->second, t))
            retired.emplace_back(id, "inactive");
        else if (!routes.allowed(d->second.lease, tunnel->claim.proxy))
            retired.emplace_back(id, "ineligible");
        else if (tunnel->ready && t - tunnel->readyAt >= cfg.standbyTtlMs)
            retired.emplace_back(id, "ttl");
    }
    for (const auto &[id, cause] : retired)
        closeTunnel(id, cause);
    TunnelCounts counts;
    std::unordered_map<std::string, std::vector<std::uint64_t>> pendingByDest, readyByDest;
    std::vector<std::uint64_t> allPending, allReady;
    pendingByDest.reserve(destinations.size());
    readyByDest.reserve(destinations.size());
    for (const auto &[id, tunnel] : tunnels) {
        if (tunnel->session)
            continue;
        ++counts.standby;
        auto &entry = counts.byDestination[tunnel->destination];
        if (tunnel->ready) {
            ++entry.ready;
            readyByDest[tunnel->destination].push_back(id);
            allReady.push_back(id);
        } else {
            ++entry.pending;
            pendingByDest[tunnel->destination].push_back(id);
            allPending.push_back(id);
        }
    }
    auto closeCounted = [&](std::uint64_t id, const char *cause) {
        const auto it = tunnels.find(id);
        if (it == tunnels.end() || it->second->session)
            return;
        auto &entry = counts.byDestination[it->second->destination];
        if (it->second->ready)
            --entry.ready;
        else
            --entry.pending;
        --counts.standby;
        closeTunnel(id, cause);
    };
    // Cancel pending openings before closing useful ready entries when a limit drops.
    auto trim = [&](const std::vector<std::uint64_t> &pending, const std::vector<std::uint64_t> &ready,
                    int excess, const char *cause) {
        for (const auto *list : {&pending, &ready})
            for (const auto id : *list)
                if (excess > 0 && tunnels.contains(id)) {
                    closeCounted(id, cause);
                    --excess;
                }
    };
    static const std::vector<std::uint64_t> none;
    for (const auto &[key, d] : destinations) {
        const int excess = counts.held(key) - desired(d, t);
        if (excess <= 0)
            continue;
        const auto pending = pendingByDest.find(key);
        const auto ready = readyByDest.find(key);
        trim(pending == pendingByDest.end() ? none : pending->second,
             ready == readyByDest.end() ? none : ready->second, excess, "above_target");
    }
    if (const int excess = counts.standby - cfg.standbyTotal; excess > 0)
        trim(allPending, allReady, excess, "global_cap");
    std::unordered_set<std::string> cold;
    for (const auto &[id, session] : sessions)
        if (!session->established)
            cold.insert(session->destination);
    std::vector<std::string> refills, erase;
    const Tick window = Tick(cfg.standbyIdleSec) * 1000;
    for (const auto &[key, d] : destinations) {
        const int wanted = desired(d, t);
        const int held = counts.held(key);
        const bool deficit = wanted > held && counts.standby < cfg.standbyTotal;
        const bool validate = held && d.nextValidation <= t;
        if (!cold.contains(key) && !d.resolving && ((deficit && d.nextRefill <= t) || validate))
            refills.push_back(key);
        if (!wanted && !held && !d.resolving && t - d.lastDemand >= window)
            erase.push_back(key);
    }
    for (const auto &key : erase)
        destinations.erase(key);
    // One opening per batch: sparse destinations go first, equal deficits rotate fairly.
    struct Refill {
        std::string key;
        int held;
        bool afterCursor;
    };
    std::vector<Refill> ordered;
    ordered.reserve(refills.size());
    for (const auto &key : refills)
        ordered.push_back({key, counts.held(key), key > refillCursor});
    std::stable_sort(ordered.begin(), ordered.end(), [](const Refill &a, const Refill &b) {
        if (a.held != b.held)
            return a.held < b.held;
        if (a.afterCursor != b.afterCursor)
            return a.afterCursor > b.afterCursor;
        return a.key < b.key;
    });
    for (const auto &row : ordered) {
        refill(row.key);
        refillCursor = row.key;
    }
    const Tick idleMs = std::max<Tick>(cfg.standbyTtlMs, window);
    if (t >= nextPrune) {
        routes.prune(idleMs, t);
        nextPrune = t + std::min<Tick>(1000, std::max<Tick>(1, idleMs / 2));
    }
    armController(&counts);
}
} // namespace anydrip
