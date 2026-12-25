#include "state.hpp"
#include <cmath>

namespace anydrip {
std::string ProxyRelay::State::destinationKey(const RouteLease &lease, const std::string &authority) {
    return lease.scope + "\n" + lease.generation + "\n" + authority;
}

int ProxyRelay::State::desired(const Destination &d) const {
    const Tick window = Tick(cfg.standbyIdleSec) * 1000;
    if (draining || !cfg.standbyMin || !cfg.standbyTotal || now() - d.lastDemand >= window)
        return 0;
    if (!cfg.adaptive)
        return cfg.standbyMin;
    const double age = double(std::max<Tick>(0, now() - d.lastDemand)) / double(window);
    const double rate = d.arrival * std::exp(-age);
    const double setup = d.setupMs > 0 ? d.setupMs : std::min(cfg.connectMs, cfg.budgetMs);
    return std::clamp(cfg.standbyMin + int(std::ceil(rate * setup / 1000.0)), cfg.standbyMin, cfg.standbyMax);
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
    // Bounded history; an evicted or inactive entry no longer keeps credentials alive.
    if (!destinations.contains(s->destination) && destinations.size() >= std::size_t(cfg.destinationHistory)) {
        auto oldest = destinations.end();
        for (auto it = destinations.begin(); it != destinations.end(); ++it)
            if (!readyCount(it->first) && !pendingCount(it->first) && !it->second.resolving &&
                (oldest == destinations.end() || it->second.lastDemand < oldest->second.lastDemand))
                oldest = it;
        if (oldest == destinations.end())
            return;
        destinations.erase(oldest);
    }
    auto &d = destinations[s->destination];
    if (d.lastDemand) {
        const double rate = 1000.0 / double(std::max<Tick>(1, now() - d.lastDemand));
        const double weight = cfg.latencyWeightPercent / 100.0;
        d.arrival = d.arrival == 0 ? rate : d.arrival * (1 - weight) + rate * weight;
    }
    d.key = s->destination;
    d.authority = s->authority;
    d.authorization = s->authorization;
    d.lease = s->lease;
    d.lease.request.clear();
    d.lease.trace.clear();
    d.lastDemand = now();
    d.lastDemandEpoch = epoch();
    d.nextRefill = 0;
    d.nextValidation = now() + cfg.checkMs;
    // A new generation retires old idle tunnels immediately; active inference is untouched.
    std::vector<std::uint64_t> stale;
    for (const auto &[id, t] : tunnels)
        if (!t->session && t->claim.scope == s->lease.scope && t->lease.generation != s->lease.generation)
            stale.push_back(id);
    for (const auto id : stale)
        closeTunnel(id, "generation");
    if (desired(d) > readyCount(d.key) + pendingCount(d.key) && standbyCount() >= cfg.standbyTotal) {
        std::uint64_t donor = 0;
        int donorCount = 0;
        Tick oldest = now() + 1;
        for (const auto &[id, t] : tunnels) {
            const auto owner = destinations.find(t->destination);
            if (t->session || t->destination == d.key || owner == destinations.end())
                continue;
            const int count = readyCount(t->destination) + pendingCount(t->destination);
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

void ProxyRelay::State::armController() {
    if (draining || stopped || controllerArmed)
        return;
    bool standby = false;
    for (const auto &[key, d] : destinations)
        standby |= desired(d) || readyCount(key) || pendingCount(key) || d.resolving;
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
    for (auto &[key, d] : destinations)
        if (d.resolving && now() - d.resolveAt >= cfg.budgetMs) {
            d.resolving = false;
            d.revision = ++sequence;
            d.nextRefill = d.nextValidation = now() + cfg.retryMs;
        }
    std::vector<std::pair<std::uint64_t, const char *>> retired;
    for (const auto &[id, t] : tunnels) {
        if (t->session)
            continue;
        const auto d = destinations.find(t->destination);
        if (d == destinations.end() || !desired(d->second))
            retired.emplace_back(id, "inactive");
        else if (!routes.allowed(d->second.lease, t->claim.proxy))
            retired.emplace_back(id, "ineligible");
        else if (t->ready && now() - t->readyAt >= cfg.standbyTtlMs)
            retired.emplace_back(id, "ttl");
    }
    for (const auto &[id, cause] : retired)
        closeTunnel(id, cause);
    // Cancel pending openings before closing useful ready entries when a limit drops.
    auto trim = [&](int excess, const std::string *destination, const char *cause) {
        std::vector<std::uint64_t> pending, ready;
        for (const auto &[id, t] : tunnels)
            if (!t->session && (!destination || t->destination == *destination))
                (t->ready ? ready : pending).push_back(id);
        for (const auto *list : {&pending, &ready})
            for (const auto id : *list)
                if (excess-- > 0)
                    closeTunnel(id, cause);
    };
    for (const auto &[key, d] : destinations)
        if (const int excess = readyCount(key) + pendingCount(key) - desired(d); excess > 0)
            trim(excess, &key, "above_target");
    if (const int excess = standbyCount() - cfg.standbyTotal; excess > 0)
        trim(excess, nullptr, "global_cap");
    std::vector<std::string> refills, erase;
    const Tick window = Tick(cfg.standbyIdleSec) * 1000;
    for (const auto &[key, d] : destinations) {
        const bool cold = std::any_of(sessions.begin(), sessions.end(), [&](const auto &row) {
            return row.second->destination == key && !row.second->established;
        });
        const int held = readyCount(key) + pendingCount(key);
        const bool deficit = desired(d) > held && standbyCount() < cfg.standbyTotal;
        const bool validate = held && d.nextValidation <= now();
        if (!cold && !d.resolving && ((deficit && d.nextRefill <= now()) || validate))
            refills.push_back(key);
        if (!desired(d) && !held && !d.resolving && now() - d.lastDemand >= window)
            erase.push_back(key);
    }
    for (const auto &key : erase)
        destinations.erase(key);
    // One opening per batch: sparse destinations go first, equal deficits rotate fairly.
    auto distance = [&](const std::string &key) { return key > refillCursor ? 0 : 1; };
    std::stable_sort(refills.begin(), refills.end(), [&](const auto &a, const auto &b) {
        const int left = readyCount(a) + pendingCount(a), right = readyCount(b) + pendingCount(b);
        if (left != right)
            return left < right;
        if (distance(a) != distance(b))
            return distance(a) < distance(b);
        return a < b;
    });
    for (const auto &key : refills) {
        refill(key);
        refillCursor = key;
    }
    routes.prune(std::max<Tick>(cfg.standbyTtlMs, window));
    armController();
}
} // namespace anydrip
