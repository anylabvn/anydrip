#pragma once
#include "anydrip/control/admin.hpp"
#include "anydrip/control/reconciler.hpp"
#include "anydrip/core/metrics.hpp"
#include "anydrip/core/settings.hpp"
#include "anydrip/network/proxy_relay.hpp"
#include "router_watch.hpp"
#include <unordered_map>

// State shared by the control-plane source files. Members are owned by the control
// thread unless the comment says IO.
namespace anydrip {
struct RelayLease {
    std::string member, preferred, trace;
    Tick expires = 0;
};

struct ControlContext {
    ControlContext(Database &db, Options options, asio::io_context &io, Gateway &gateway, SettingsPtr settings);

    Database &db;
    const Options opt;
    asio::io_context &io;
    Gateway &gateway;                                   // IO
    std::function<void(SettingsPtr)> settingsListener;  // IO
    std::unique_ptr<ProxyRelay> relay;                  // IO
    bool relayStopped = false;                          // IO

    SettingsPtr settings; // control thread: replaced only here, read from a control job
    // Hot-path copies of settings read on every bridge call, refreshed by applySettings.
    int candidatesPerRequest = 4, providerCallTimeoutSec = 155, probeTimeoutSec = 20;
    std::shared_ptr<std::atomic_bool> alive = std::make_shared<std::atomic_bool>(true);
    std::shared_ptr<std::atomic_int> usableProxies = std::make_shared<std::atomic_int>(0);
    std::string relaySecret;                            // constant after construction
    std::unordered_map<std::string, RelayLease> leases; // keyed by relay user name
    std::map<std::string, std::size_t> turns;           // round-robin position per fleet
    std::map<std::string, int> inflight;                // requests currently served per member
    std::map<std::string, Tick> problemSince;
    DurationHistogram selectionLatency;                 // bridge: member and proxy selection per call
    asio::thread_pool control{1}, views{1};             // views: blocking read-only calls
    std::unique_ptr<Supply> supply;
    std::unique_ptr<Reconciler> reconciler;
    std::unique_ptr<RouterWatch> watch;
    asio::thread_pool probes{4};                        // blocking provider probes (opencode TLS)

    void post(std::function<void()> job);
    void log(const std::string &area, const std::string &event, J meta = J::object());
    void applySettings(SettingsPtr next);
};

// Relay and bridge entry points (IO thread).
void serveBridge(ControlContext &context, Peer client);
void resolveRoute(ControlContext &context, std::string authorization, std::string authority, LeaseReady ready);
void relayEvent(ControlContext &context, J event);
void probeMember(ControlContext &context, std::string fleetId, std::string memberId, std::string header,
                 std::string kind, std::string model); // any thread
// One direct call to proxy.checkUrl, on a worker; the answer comes back as true when reachable.
void checkAddress(ControlContext &context, std::function<void(bool)> done);

J monitorSnapshot(ControlContext &context, J gateway, J tunnel); // control thread
void migrateProfiles(ControlContext &context);
} // namespace anydrip
