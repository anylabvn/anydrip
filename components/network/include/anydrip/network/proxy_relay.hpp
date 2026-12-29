#pragma once
#include "anydrip/network/http.hpp"
#include "anydrip/network/trace.hpp"

namespace anydrip {
class Settings;

// What the owner of proxy inventory allows one CONNECT to use. A non-empty `denied` refuses it.
struct RouteLease {
    std::string scope, generation, request, preferred, denied;
    std::vector<std::string> routes;
    bool exclusive = false, rotate = true;
    // A member-scoped exclusive lease owns its proxy: warm tunnels of another scope on it are
    // stale (a retired member's standby) and must not hold the proxy's reservation.
    bool preemptWarm = false;
    std::string trace, fleet, provider; // correlation only; copied into events and spans
};
using LeaseReady = std::function<void(RouteLease)>;

// Authenticated loopback CONNECT relay through leased proxies.
// IO-thread owned. Resolve and sink callbacks run on that same IO context.
class ProxyRelay {
  public:
    using Resolve = std::function<void(std::string authorization, std::string authority, LeaseReady ready)>;
    struct Hooks {
        Sink event; // {event:route_ready|route_failed|route_cancelled|tunnel_open|tunnel_closed|tunnel_rejected,...}
        Sink span;  // trace spans, hop "tunnel"
    };
    // listenerLimit: connection cap of the listener that hands CONNECT sockets to serve().
    ProxyRelay(asio::io_context &, int listenerLimit, std::shared_ptr<const Settings>, Resolve, Hooks);
    ~ProxyRelay();
    ProxyRelay(const ProxyRelay &) = delete;
    ProxyRelay &operator=(const ProxyRelay &) = delete;
    void serve(Peer, std::string tail);
    void configure(std::shared_ptr<const Settings>); // established tunnels are never cut
    J stats(); // contract section 4, output.tunnel
    void beginShutdown(); // stop admission and background work, keep admitted tunnels
    void stop();

  private:
    struct State;
    std::shared_ptr<State> state;
};
} // namespace anydrip
