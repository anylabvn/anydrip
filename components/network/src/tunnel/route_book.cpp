#include "route_book.hpp"
#include "address.hpp"

namespace anydrip::tunnel {
bool RouteBook::allowed(const RouteLease &lease, const std::string &proxy) const {
    if (std::find(lease.routes.begin(), lease.routes.end(), proxy) == lease.routes.end())
        return false;
    const auto it = reservations.find(proxy);
    if (it == reservations.end())
        return true;
    for (const auto &[owner, count] : it->second.exclusive)
        if (count && owner != lease.scope)
            return false;
    if (lease.exclusive)
        for (const auto &[owner, count] : it->second.scopes)
            if (count && owner != lease.scope)
                return false;
    return true;
}

int RouteBook::load(const std::string &proxy) const {
    const auto it = reservations.find(proxy);
    return it == reservations.end() ? 0 : it->second.total;
}

std::vector<std::string> RouteBook::ranked(const RouteLease &lease, const std::string &authority,
                                           Tick *skipped) const {
    std::vector<std::string> result;
    for (const auto &proxy : lease.routes) {
        if (!allowed(lease, proxy))
            continue;
        const auto it = circuits.find({proxy, authority});
        if (it != circuits.end() && (it->second.blocked > now() || it->second.halfOpen)) {
            if (skipped)
                ++*skipped;
            continue;
        }
        result.push_back(proxy);
    }
    auto score = [&](const std::string &proxy) {
        const double measured = latency(proxy, authority);
        return (measured == 0 ? cfg.unmeasuredLatencyMs : measured) *
               (1.0 + load(proxy) * cfg.loadPenaltyPercent / 100.0);
    };
    std::stable_sort(result.begin(), result.end(), [&](const auto &a, const auto &b) {
        if ((a == lease.preferred) != (b == lease.preferred))
            return a == lease.preferred;
        return score(a) < score(b);
    });
    return result;
}

std::optional<RouteClaim> RouteBook::claim(const RouteLease &lease, const std::string &proxy,
                                           const std::string &authority) {
    const Key key{proxy, authority};
    // Bound the history without evicting routes that are live or cooling down.
    if (!circuits.contains(key) && circuits.size() >= std::size_t(cfg.routeHistory)) {
        auto oldest = circuits.end();
        for (auto it = circuits.begin(); it != circuits.end(); ++it)
            if (!it->second.opening && !reservations.contains(it->first.first) && it->second.blocked <= now() &&
                (oldest == circuits.end() || it->second.touched < oldest->second.touched))
                oldest = it;
        if (oldest == circuits.end())
            return {};
        circuits.erase(oldest);
    }
    auto &circuit = circuits[key];
    if (circuit.blocked > now() || circuit.halfOpen || !allowed(lease, proxy))
        return {};
    RouteClaim claim{proxy, authority, lease.scope, lease.exclusive, true, true, circuit.failures > 0};
    auto &reservation = reservations[proxy];
    ++reservation.total;
    ++reservation.scopes[claim.scope];
    if (claim.exclusive)
        ++reservation.exclusive[claim.scope];
    circuit.halfOpen = claim.halfOpen;
    ++circuit.opening;
    circuit.touched = now();
    return claim;
}

void RouteBook::setExclusive(RouteClaim &claim, bool exclusive) {
    if (claim.exclusive == exclusive || !claim.reserved)
        return;
    auto &reservation = reservations.at(claim.proxy);
    if (exclusive)
        ++reservation.exclusive[claim.scope];
    else if (--reservation.exclusive[claim.scope] == 0)
        reservation.exclusive.erase(claim.scope);
    claim.exclusive = exclusive;
}

void RouteBook::settle(RouteClaim &claim) {
    if (!std::exchange(claim.opening, false))
        return;
    const auto it = circuits.find({claim.proxy, claim.authority});
    if (it == circuits.end())
        return;
    if (it->second.opening > 0)
        --it->second.opening;
    if (std::exchange(claim.halfOpen, false))
        it->second.halfOpen = false;
}

void RouteBook::release(RouteClaim &claim) {
    settle(claim);
    if (!std::exchange(claim.reserved, false))
        return;
    const auto it = reservations.find(claim.proxy);
    if (it == reservations.end())
        return;
    auto &reservation = it->second;
    if (--reservation.scopes[claim.scope] == 0)
        reservation.scopes.erase(claim.scope);
    if (claim.exclusive && --reservation.exclusive[claim.scope] == 0)
        reservation.exclusive.erase(claim.scope);
    if (--reservation.total == 0)
        reservations.erase(it);
}

void RouteBook::ready(const RouteClaim &claim, Tick startedAt, Tick elapsed) {
    auto &circuit = circuits[{claim.proxy, claim.authority}];
    const double weight = cfg.latencyWeightPercent / 100.0;
    circuit.latencyMs = circuit.latencyMs == 0 ? double(elapsed)
                                               : circuit.latencyMs * (1 - weight) + double(elapsed) * weight;
    // A late success from an older attempt cannot erase newer failure evidence.
    if (startedAt >= circuit.failedAt) {
        circuit.failures = 0;
        circuit.blocked = 0;
    }
    circuit.touched = now();
    circuit.lastAt = epoch();
    ++circuit.connected;
}

void RouteBook::failed(RouteClaim &claim, const std::string &error) {
    settle(claim);
    auto &circuit = circuits[{claim.proxy, claim.authority}];
    circuit.touched = circuit.failedAt = now();
    circuit.lastAt = epoch();
    circuit.lastError = error;
    ++circuit.errors;
    // Cooldown is per destination: a CONNECT rejection does not prove the proxy is globally dead.
    ++circuit.failures;
    Tick factor = 1;
    for (int i = 1; i < circuit.failures && factor < cfg.pauseMaxFactor; ++i)
        factor *= 2;
    circuit.blocked = now() + Tick(cfg.pauseMs) * std::min<Tick>(factor, cfg.pauseMaxFactor);
}

void RouteBook::selected(const RouteClaim &claim) { ++circuits[{claim.proxy, claim.authority}].picks; }

void RouteBook::traffic(const RouteClaim &claim, Tick up, Tick down) {
    const auto it = circuits.find({claim.proxy, claim.authority});
    if (it == circuits.end())
        return;
    it->second.bytesUp += up;
    it->second.bytesDown += down;
}

Tick RouteBook::blockedUntil(const std::string &proxy, const std::string &authority) const {
    const auto it = circuits.find({proxy, authority});
    return it == circuits.end() ? 0 : it->second.blocked;
}

double RouteBook::latency(const std::string &proxy, const std::string &authority) const {
    const auto it = circuits.find({proxy, authority});
    return it == circuits.end() ? 0 : it->second.latencyMs;
}

void RouteBook::prune(Tick idleMs) {
    std::erase_if(circuits, [&](const auto &row) {
        const auto &circuit = row.second;
        return !circuit.opening && !reservations.contains(row.first.first) && circuit.blocked <= now() &&
               now() - circuit.touched >= idleMs;
    });
}

J RouteBook::rows(std::size_t limit) const {
    std::vector<const std::pair<const Key, Circuit> *> ordered;
    for (const auto &row : circuits)
        ordered.push_back(&row);
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](auto *a, auto *b) { return a->second.touched > b->second.touched; });
    if (ordered.size() > limit)
        ordered.resize(limit);
    J result = J::array();
    for (const auto *row : ordered) {
        const auto &[key, c] = *row;
        const auto remaining = std::max<Tick>(0, c.blocked - now());
        result.push_back({{"proxy", safeProxy(key.first)}, {"target", key.second},
            {"state", c.halfOpen ? "half_open" : remaining ? "cooldown" : c.failures ? "recovering" : "ready"},
            {"failures", c.failures}, {"blockedUntil", remaining ? epoch() + remaining : 0},
            {"inFlight", load(key.first)}, {"connecting", c.opening},
            {"ewmaMs", c.latencyMs == 0 ? J(nullptr) : J(c.latencyMs)}, {"picks", c.picks},
            {"connected", c.connected}, {"failed", c.errors}, {"bytesUp", c.bytesUp},
            {"bytesDown", c.bytesDown}, {"lastError", c.lastError}, {"lastAt", c.lastAt}});
    }
    return result;
}
} // namespace anydrip::tunnel
