#include "route_book.hpp"
#include "address.hpp"
#include <algorithm>

namespace anydrip::tunnel {
namespace {
std::string ownerOf(const RouteLease &lease) { return lease.fleet.empty() ? lease.scope : lease.fleet; }
} // namespace

bool RouteBook::allowedReserved(const RouteLease &lease, const std::string &proxy) const {
    const auto it = reservations.find(proxy);
    if (it == reservations.end())
        return true;
    const auto owner = ownerOf(lease);
    for (const auto &[held, count] : it->second.exclusive)
        if (count && held != owner)
            return false;
    if (lease.exclusive)
        for (const auto &[held, count] : it->second.scopes)
            if (count && held != owner)
                return false;
    return true;
}

bool RouteBook::allowed(const RouteLease &lease, const std::string &proxy) const {
    if (std::find(lease.routes.begin(), lease.routes.end(), proxy) == lease.routes.end())
        return false;
    return allowedReserved(lease, proxy);
}

int RouteBook::load(const std::string &proxy) const {
    const auto it = reservations.find(proxy);
    return it == reservations.end() ? 0 : it->second.total;
}

std::vector<std::string> RouteBook::ranked(const RouteLease &lease, const std::string &authority,
                                           Tick *skipped) const {
    const Tick t = now();
    std::vector<std::pair<std::string, double>> scored;
    scored.reserve(lease.routes.size());
    for (const auto &proxy : lease.routes) {
        if (!allowedReserved(lease, proxy))
            continue;
        const auto it = circuits.find({proxy, authority});
        if (it != circuits.end() && (it->second.blocked > t || it->second.halfOpen)) {
            if (skipped)
                ++*skipped;
            continue;
        }
        const double measured = it == circuits.end() ? 0 : it->second.latencyMs;
        const double score = (measured == 0 ? cfg.unmeasuredLatencyMs : measured) *
                             (1.0 + load(proxy) * cfg.loadPenaltyPercent / 100.0);
        scored.emplace_back(proxy, score);
    }
    std::stable_sort(scored.begin(), scored.end(), [&](const auto &a, const auto &b) {
        if ((a.first == lease.preferred) != (b.first == lease.preferred))
            return a.first == lease.preferred;
        return a.second < b.second;
    });
    std::vector<std::string> result;
    result.reserve(scored.size());
    for (auto &[proxy, score] : scored)
        result.push_back(std::move(proxy));
    return result;
}

std::optional<RouteClaim> RouteBook::claim(const RouteLease &lease, const std::string &proxy,
                                           const std::string &authority) {
    const Key key{proxy, authority};
    const Tick t = now();
    // Bound the history without evicting routes that are live or cooling down.
    if (!circuits.contains(key) && circuits.size() >= std::size_t(cfg.routeHistory)) {
        auto oldest = circuits.end();
        for (auto it = circuits.begin(); it != circuits.end(); ++it)
            if (!it->second.opening && !reservations.contains(it->first.first) && it->second.blocked <= t &&
                (oldest == circuits.end() || it->second.touched < oldest->second.touched))
                oldest = it;
        if (oldest == circuits.end())
            return {};
        circuits.erase(oldest);
    }
    auto &circuit = circuits[key];
    if (circuit.blocked > t || circuit.halfOpen || !allowed(lease, proxy))
        return {};
    RouteClaim claim;
    claim.proxy = proxy;
    claim.authority = authority;
    claim.scope = lease.scope;
    claim.owner = ownerOf(lease);
    claim.exclusive = lease.exclusive;
    claim.reserved = true;
    claim.opening = true;
    claim.halfOpen = circuit.failures > 0;
    claim.circuit = &circuit;
    auto &reservation = reservations[proxy];
    ++reservation.total;
    ++reservation.scopes[claim.owner];
    if (claim.exclusive)
        ++reservation.exclusive[claim.owner];
    circuit.halfOpen = claim.halfOpen;
    ++circuit.opening;
    circuit.touched = t;
    return claim;
}

void RouteBook::setExclusive(RouteClaim &claim, bool exclusive) {
    if (claim.exclusive == exclusive || !claim.reserved)
        return;
    auto &reservation = reservations.at(claim.proxy);
    if (exclusive)
        ++reservation.exclusive[claim.owner];
    else if (--reservation.exclusive[claim.owner] == 0)
        reservation.exclusive.erase(claim.owner);
    claim.exclusive = exclusive;
}

void RouteBook::settle(RouteClaim &claim) {
    if (!std::exchange(claim.opening, false))
        return;
    auto *circuit = claim.circuit;
    if (!circuit)
        return;
    if (circuit->opening > 0)
        --circuit->opening;
    if (std::exchange(claim.halfOpen, false))
        circuit->halfOpen = false;
}

void RouteBook::release(RouteClaim &claim) {
    settle(claim);
    if (!std::exchange(claim.reserved, false)) {
        claim.circuit = nullptr;
        return;
    }
    const auto it = reservations.find(claim.proxy);
    if (it != reservations.end()) {
        auto &reservation = it->second;
        if (--reservation.scopes[claim.owner] == 0)
            reservation.scopes.erase(claim.owner);
        if (claim.exclusive && --reservation.exclusive[claim.owner] == 0)
            reservation.exclusive.erase(claim.owner);
        if (--reservation.total == 0)
            reservations.erase(it);
    }
    claim.circuit = nullptr;
}

void RouteBook::ready(const RouteClaim &claim, Tick startedAt, Tick elapsed) {
    auto *circuit = claim.circuit;
    if (!circuit)
        return;
    const double weight = cfg.latencyWeightPercent / 100.0;
    circuit->latencyMs = circuit->latencyMs == 0 ? double(elapsed)
                                                 : circuit->latencyMs * (1 - weight) + double(elapsed) * weight;
    // A late success from an older attempt cannot erase newer failure evidence.
    if (startedAt >= circuit->failedAt) {
        circuit->failures = 0;
        circuit->blocked = 0;
    }
    circuit->touched = now();
    circuit->lastAt = epoch();
    ++circuit->connected;
}

void RouteBook::failed(RouteClaim &claim, const std::string &error) {
    settle(claim);
    auto *circuit = claim.circuit;
    if (!circuit)
        return;
    const Tick t = now();
    circuit->touched = circuit->failedAt = t;
    circuit->lastAt = epoch();
    circuit->lastError = error;
    ++circuit->errors;
    // Cooldown is per destination: a CONNECT rejection does not prove the proxy is globally dead.
    ++circuit->failures;
    Tick factor = 1;
    for (int i = 1; i < circuit->failures && factor < cfg.pauseMaxFactor; ++i)
        factor *= 2;
    circuit->blocked = t + Tick(cfg.pauseMs) * std::min<Tick>(factor, cfg.pauseMaxFactor);
}

void RouteBook::selected(const RouteClaim &claim) {
    if (claim.circuit)
        ++claim.circuit->picks;
}

void RouteBook::traffic(const RouteClaim &claim, Tick up, Tick down) {
    if (!claim.circuit)
        return;
    claim.circuit->bytesUp += up;
    claim.circuit->bytesDown += down;
}

Tick RouteBook::blockedUntil(const std::string &proxy, const std::string &authority) const {
    const auto it = circuits.find({proxy, authority});
    return it == circuits.end() ? 0 : it->second.blocked;
}

double RouteBook::latency(const std::string &proxy, const std::string &authority) const {
    const auto it = circuits.find({proxy, authority});
    return it == circuits.end() ? 0 : it->second.latencyMs;
}

void RouteBook::prune(Tick idleMs, Tick t) {
    std::erase_if(circuits, [&](const auto &row) {
        const auto &circuit = row.second;
        return !circuit.opening && !reservations.contains(row.first.first) && circuit.blocked <= t &&
               t - circuit.touched >= idleMs;
    });
}

J RouteBook::rows(std::size_t limit) const {
    std::vector<const std::pair<const Key, RouteCircuit> *> ordered;
    ordered.reserve(circuits.size());
    for (const auto &row : circuits)
        ordered.push_back(&row);
    auto newer = [](auto *a, auto *b) { return a->second.touched > b->second.touched; };
    if (ordered.size() > limit) {
        std::partial_sort(ordered.begin(), ordered.begin() + std::ptrdiff_t(limit), ordered.end(), newer);
        ordered.resize(limit);
    } else {
        std::stable_sort(ordered.begin(), ordered.end(), newer);
    }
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
