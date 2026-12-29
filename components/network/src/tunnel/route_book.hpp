#pragma once
#include "anydrip/network/proxy_relay.hpp"
#include "anydrip/network/tunnel_config.hpp"
#include <optional>

namespace anydrip::tunnel {
struct RouteCircuit {
    int failures = 0, opening = 0;
    Tick blocked = 0, touched = 0, failedAt = 0;
    bool halfOpen = false;
    double latencyMs = 0;
    Tick picks = 0, connected = 0, errors = 0, bytesUp = 0, bytesDown = 0, lastAt = 0;
    std::string lastError;
};

// What one tunnel holds on one route: a load reservation and, while dialing, a circuit slot.
// `owner` is the fleet that owns the reservation: member-scoped and fleet-level tunnels of the
// same exclusive fleet share its proxy, while another fleet is kept out.
struct RouteClaim {
    std::string proxy, authority, scope, owner;
    bool exclusive = false, reserved = false, opening = false, halfOpen = false;
    RouteCircuit *circuit = nullptr; // stable while reserved; avoids a map lookup per chunk
};

// Health circuits, latency and statistics for each pair of proxy and destination, plus the
// load reservations on each proxy.
class RouteBook {
  public:
    explicit RouteBook(const TunnelConfig &config) : cfg(config) {}
    bool allowed(const RouteLease &lease, const std::string &proxy) const;
    // Usable routes, preferred first, then by latency weighted with load.
    std::vector<std::string> ranked(const RouteLease &lease, const std::string &authority, Tick *skipped) const;
    std::optional<RouteClaim> claim(const RouteLease &lease, const std::string &proxy, const std::string &authority);
    void setExclusive(RouteClaim &claim, bool exclusive);
    void settle(RouteClaim &claim); // dialing finished, whatever the result
    void release(RouteClaim &claim);
    void ready(const RouteClaim &claim, Tick startedAt, Tick elapsed);
    void failed(RouteClaim &claim, const std::string &error);
    void selected(const RouteClaim &claim);
    void traffic(const RouteClaim &claim, Tick up, Tick down);
    Tick blockedUntil(const std::string &proxy, const std::string &authority) const;
    double latency(const std::string &proxy, const std::string &authority) const; // 0: unmeasured
    bool empty() const { return circuits.empty(); }
    void prune(Tick idleMs, Tick t);
    J rows(std::size_t limit) const;

  private:
    using Key = std::pair<std::string, std::string>; // proxy, destination authority
    struct Reservation {
        int total = 0;
        std::map<std::string, int> scopes, exclusive; // keyed by fleet owner, not member scope
    };
    const TunnelConfig &cfg;
    std::map<Key, RouteCircuit> circuits;
    std::map<std::string, Reservation> reservations;
    int load(const std::string &proxy) const;
    bool allowedReserved(const RouteLease &lease, const std::string &proxy) const;
};
} // namespace anydrip::tunnel
