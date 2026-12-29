#pragma once
#include "anydrip/network/curl_loop.hpp"
#include "anydrip/network/proxy_relay.hpp"
#include "anydrip/network/tunnel_config.hpp"
#include "metrics.hpp"
#include "route_book.hpp"
#include <unordered_map>

namespace anydrip {
// One byte window per direction of a tunnel; a fixed memory bound, not a tuning knob.
inline constexpr std::size_t tunnelChunk = 32768;

struct ProxyRelay::State : std::enable_shared_from_this<ProxyRelay::State> {
    // Recent demand for one scope and destination; drives the warm standby pool.
    struct Destination {
        std::string key, authority, authorization;
        RouteLease lease;
        Tick lastDemand = 0, lastDemandEpoch = 0, nextRefill = 0, nextValidation = 0, resolveAt = 0;
        double arrival = 0, setupMs = 0;
        bool resolving = false;
        std::uint64_t revision = 0;
    };
    struct Session {
        std::uint64_t id;
        Peer client;
        std::string authority, authorization, destination;
        RouteLease lease;
        Tick start, deadline;
        asio::steady_timer timer, backup;
        std::set<std::string> tried, attempted;
        std::set<std::uint64_t> candidates;
        std::uint64_t winner = 0, revision = 0;
        std::array<char, tunnelChunk> up;
        std::size_t upSize = 0, upOffset = 0;
        bool reading = false, eof = false, established = false, validating = false, announced = false, warm = false;
        Tick bytesUp = 0, bytesDown = 0;
        Session(asio::io_context &io, std::uint64_t n, Peer c)
            : id(n), client(std::move(c)), start(now()), deadline(0), timer(io), backup(io) {}
    };
    struct Tunnel {
        std::uint64_t id, session = 0;
        std::string authority, destination;
        tunnel::RouteClaim claim;
        RouteLease lease;
        CURL *easy = nullptr;
        tcp::socket socket;
        asio::steady_timer retry;
        Tick started = 0, readyAt = 0;
        int retryDelay = 0, dialMs = 0; // dialMs: the timeout this dial was actually given
        bool ready = false, readWait = false, writeWait = false, writing = false, retrying = false,
             sendClosed = false, remoteEof = false, clientSendClosed = false, validating = false,
             setupFinished = false, warmAttempt = false;
        std::array<char, tunnelChunk> down;
        Tunnel(asio::io_context &io, std::uint64_t n) : id(n), socket(io), retry(io) {}
        ~Tunnel();
    };

    struct TunnelCounts {
        struct Entry { int ready = 0, pending = 0; };
        std::unordered_map<std::string, Entry> byDestination;
        int standby = 0;
        int held(const std::string &key) const {
            const auto it = byDestination.find(key);
            return it == byDestination.end() ? 0 : it->second.ready + it->second.pending;
        }
    };

    asio::io_context &io;
    const int listenerLimit;
    TunnelConfig cfg;
    Resolve resolve;
    Hooks hooks;
    CurlLoop loop;
    asio::steady_timer controller;
    tunnel::RouteBook routes{cfg};
    tunnel::Metrics metrics;
    bool draining = false, stopped = false, controllerArmed = false;
    std::uint64_t sequence = 0, configuration = 0;
    Tick nextPrune = 0;
    std::string refillCursor;
    std::map<std::uint64_t, std::shared_ptr<Session>> sessions;
    std::map<std::uint64_t, std::shared_ptr<Tunnel>> tunnels;
    std::map<std::string, Destination> destinations;
    std::unordered_map<std::string, std::string> scopeGenerations;

    State(asio::io_context &, int, TunnelConfig, Resolve, Hooks);
    ~State();
    // relay.cpp
    void configure(TunnelConfig);
    void beginShutdown();
    void stop();
    void emit(const char *event, const RouteLease &, const std::string &proxy, const std::string &authority,
              Tick ms, const std::string &error = {}, bool warm = false, Tick up = 0, Tick down = 0);
    void span(const char *name, const RouteLease &, const std::string &proxy, Tick ms,
              const std::string &error, std::size_t attempt);
    std::size_t activeLimit() const;
    static bool asyncDns();
    // admission.cpp
    void serve(Peer, std::string tail);
    // session.cpp
    bool accept(RouteLease &) const;
    void resolveSession(const std::shared_ptr<Session> &, bool final = false);
    void resolvedSession(std::uint64_t, std::uint64_t, RouteLease, bool final);
    void reject(const std::shared_ptr<Session> &, const std::string &error, int status = 503);
    void finishSession(std::uint64_t, const std::string &error, bool routeFailure = false);
    // race.cpp
    void launch(const std::shared_ptr<Session> &, bool racing = false);
    void scheduleBackup(const std::shared_ptr<Session> &);
    void choose(const std::shared_ptr<Session> &, const std::shared_ptr<Tunnel> &, bool warm);
    void establish(const std::shared_ptr<Session> &, const std::shared_ptr<Tunnel> &);
    void parkLosers(const std::shared_ptr<Session> &, std::uint64_t winner);
    // dialer.cpp
    std::shared_ptr<Tunnel> open(const RouteLease &, const std::string &proxy, const std::string &authority,
                                 const std::string &destination, std::uint64_t session, int timeoutMs);
    void dialed(std::uint64_t, CURLcode);
    // True only for a dial that was given the full connect timeout and ran out of it: a dial shortened
    // by the session budget, or cut while it was still starting, is not evidence against the proxy.
    bool exhausted(const Tunnel &) const;
    void failure(const std::shared_ptr<Tunnel> &, const std::string &error);
    void closeTunnel(std::uint64_t, const std::string &cause = {});
    void retireDead(const std::shared_ptr<Tunnel> &);
    // pump.cpp
    bool cleanWarm(const std::shared_ptr<Tunnel> &);
    void readClient(const std::shared_ptr<Session> &);
    void waitTunnel(const std::shared_ptr<Tunnel> &, bool read, bool write);
    void pump(std::uint64_t);
    // warm_pool.cpp
    static std::string destinationKey(const RouteLease &, const std::string &);
    TunnelCounts countTunnels() const;
    int desired(const Destination &) const;
    int desired(const Destination &, Tick t) const;
    int readyCount(const std::string &) const;
    int pendingCount(const std::string &) const;
    int standbyCount() const;
    void demand(const std::shared_ptr<Session> &);
    void reconcile();
    void armController(const TunnelCounts *counts = nullptr);
    // warm_refill.cpp
    void refill(const std::string &);
    void refillResolved(const std::string &, std::uint64_t, RouteLease);
    void validateWarm(const std::shared_ptr<Tunnel> &);
    void commitWarm(const std::shared_ptr<Tunnel> &);
    // stats.cpp
    J stats();
};
} // namespace anydrip
