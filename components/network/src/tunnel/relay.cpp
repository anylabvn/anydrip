#include "state.hpp"
#include "address.hpp"
#include "anydrip/core/settings.hpp"

namespace anydrip {
ProxyRelay::ProxyRelay(asio::io_context &io, int listenerLimit, std::shared_ptr<const Settings> settings,
                       Resolve resolve, Hooks hooks)
    : state(std::make_shared<State>(io, listenerLimit, TunnelConfig::from(*settings), std::move(resolve),
                                    std::move(hooks))) {}
ProxyRelay::~ProxyRelay() { state->stop(); }
void ProxyRelay::serve(Peer peer, std::string tail) { state->serve(std::move(peer), std::move(tail)); }
void ProxyRelay::configure(std::shared_ptr<const Settings> settings) {
    state->configure(TunnelConfig::from(*settings));
}
J ProxyRelay::stats() { return state->stats(); }
void ProxyRelay::beginShutdown() { state->beginShutdown(); }
void ProxyRelay::stop() { state->stop(); }

ProxyRelay::State::State(asio::io_context &context, int limit, TunnelConfig config, Resolve resolver, Hooks sinks)
    : io(context), listenerLimit(limit), cfg(config), resolve(std::move(resolver)), hooks(std::move(sinks)),
      loop(context), controller(context) {
    // Tunnels own their sockets after CONNECT: curl must never keep them for reuse.
    curl_multi_setopt(loop.handle(), CURLMOPT_MAXCONNECTS, 0L);
}
ProxyRelay::State::~State() { stop(); }

bool ProxyRelay::State::asyncDns() {
    const auto *version = curl_version_info(CURLVERSION_NOW);
    return version && (version->features & CURL_VERSION_ASYNCHDNS);
}

std::size_t ProxyRelay::State::activeLimit() const {
    return std::size_t(std::max(0, std::min(listenerLimit, cfg.maxActive)));
}

void ProxyRelay::State::configure(TunnelConfig next) {
    cfg = next;
    if (draining || stopped)
        return;
    ++configuration;
    nextPrune = 0;
    // Revalidate cached permissions now, not only on the next consume.
    for (auto &[key, destination] : destinations) {
        destination.nextRefill = destination.nextValidation = 0;
        destination.resolving = false;
        ++destination.revision;
    }
    for (auto &[id, session] : sessions) {
        if (session->established)
            continue;
        std::vector<std::uint64_t> excess;
        for (const auto candidate : session->candidates)
            if (candidate != session->winner && int(session->candidates.size() - excess.size()) > cfg.parallel)
                excess.push_back(candidate);
        for (const auto candidate : excess)
            closeTunnel(candidate);
    }
    std::vector<std::shared_ptr<Tunnel>> cached;
    for (auto &[id, t] : tunnels)
        if (!t->session && t->ready)
            cached.push_back(t);
    for (const auto &t : cached)
        validateWarm(t);
    controller.cancel();
    controllerArmed = false;
    reconcile();
}

void ProxyRelay::State::beginShutdown() {
    if (stopped || std::exchange(draining, true))
        return;
    controller.cancel();
    controllerArmed = false;
    for (auto &[key, destination] : destinations) {
        destination.resolving = false;
        ++destination.revision;
    }
    // Transfer progress and foreground Resolve callbacks stay alive through the grace period.
    std::vector<std::uint64_t> idle;
    for (const auto &[id, t] : tunnels)
        if (!t->session)
            idle.push_back(id);
    for (const auto id : idle)
        closeTunnel(id, "shutdown");
}

void ProxyRelay::State::stop() {
    if (std::exchange(stopped, true))
        return;
    controller.cancel();
    controllerArmed = false;
    while (!sessions.empty())
        finishSession(sessions.begin()->first, "shutdown");
    while (!tunnels.empty())
        closeTunnel(tunnels.begin()->first, "shutdown");
    loop.close();
    destinations.clear();
    resolve = {};
    hooks = {};
}

void ProxyRelay::State::emit(const char *event, const RouteLease &lease, const std::string &proxy,
                             const std::string &authority, Tick ms, const std::string &error, bool warm,
                             Tick up, Tick down) {
    if (!hooks.event)
        return;
    J row{{"event", event}, {"scope", lease.scope}, {"generation", lease.generation},
          {"request", lease.request}, {"trace", lease.trace}, {"fleet", lease.fleet},
          {"provider", lease.provider}, {"proxy", tunnel::safeProxy(proxy)}, {"target", authority},
          {"setupMs", std::max<Tick>(0, ms)}, {"warm", warm}, {"bytesUp", up}, {"bytesDown", down},
          {"applicationBytes", up + down}, {"stage", "proxy"}, {"area", "proxyRelay"}};
    if (!error.empty())
        row["error"] = error;
    hooks.event(std::move(row));
}

void ProxyRelay::State::span(const char *name, const RouteLease &lease, const std::string &proxy, Tick ms,
                             const std::string &error, std::size_t attempt) {
    if (!hooks.span)
        return;
    ms = std::max<Tick>(0, ms);
    hooks.span(Span{lease.trace, "tunnel", name, error.empty() ? "ok" : "error", error, lease.fleet,
                    lease.provider, tunnel::safeProxy(proxy), "", epoch() - ms, ms, int(attempt)}
                   .json());
}
} // namespace anydrip
