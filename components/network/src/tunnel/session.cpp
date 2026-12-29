#include "state.hpp"
#include "address.hpp"

namespace anydrip {
namespace {
// Bounds on values returned by the inventory owner before they become map keys or curl options.
constexpr std::size_t identifierLimit = 256, proxyUrlLimit = 4096;
} // namespace

bool ProxyRelay::State::accept(RouteLease &lease) const {
    if (!lease.denied.empty() || lease.scope.empty() || lease.scope.size() > identifierLimit ||
        lease.generation.empty() || lease.generation.size() > identifierLimit)
        return false;
    std::vector<std::string> usable;
    for (auto &proxy : lease.routes) {
        if (usable.size() >= std::size_t(cfg.maxRoutes))
            break;
        if (proxy.empty() || proxy.size() > proxyUrlLimit || tunnel::safeProxy(proxy).empty())
            continue;
        if (std::find(usable.begin(), usable.end(), proxy) == usable.end())
            usable.push_back(std::move(proxy));
    }
    if (!lease.rotate && usable.size() > 1) {
        const auto preferred = std::find(usable.begin(), usable.end(), lease.preferred);
        auto only = preferred == usable.end() ? usable.front() : *preferred;
        usable.assign(1, std::move(only));
    }
    lease.routes = std::move(usable);
    return true;
}

void ProxyRelay::State::resolveSession(const std::shared_ptr<Session> &s, bool final) {
    if (stopped || !resolve)
        return;
    const auto revision = s->revision = ++sequence;
    s->validating = final;
    resolve(s->authorization, s->authority,
            [weak = weak_from_this(), id = s->id, revision, final, config = configuration](RouteLease lease) {
                auto self = weak.lock();
                if (!self || self->stopped)
                    return;
                const auto it = self->sessions.find(id);
                if (it == self->sessions.end() || it->second->revision != revision)
                    return;
                if (self->configuration != config)
                    self->resolveSession(it->second, final);
                else
                    self->resolvedSession(id, revision, std::move(lease), final);
            });
}

void ProxyRelay::State::resolvedSession(std::uint64_t id, std::uint64_t revision, RouteLease lease, bool final) {
    const auto it = sessions.find(id);
    if (it == sessions.end() || it->second->revision != revision || stopped)
        return;
    const auto s = it->second;
    if (!accept(lease))
        return reject(s, lease.denied.empty() ? "lease_rejected" : lease.denied, 407);
    if (now() >= s->deadline)
        return reject(s, "setup_timeout");
    if (!final) {
        s->lease = std::move(lease);
        ++metrics.accepted;
        demand(s);
        launch(s);
        reconcile();
        return;
    }
    const auto winner = tunnels.find(s->winner);
    if (winner == tunnels.end() || lease.scope != s->lease.scope || lease.generation != s->lease.generation ||
        !routes.allowed(lease, winner->second->claim.proxy))
        return reject(s, "lease_changed");
    if (lease.preferred != s->lease.preferred) {
        // A fresh lease can select a different route while setup is pending. Restart selection
        // before any application bytes or CONNECT success, unless the old preferred is still
        // allowed: a rotating lease (fleet-level CONNECT) changes preferred per resolve, and
        // restarting on that would loop until the setup deadline.
        const bool oldPreferredAllowed =
            std::find(lease.routes.begin(), lease.routes.end(), s->lease.preferred) != lease.routes.end() &&
            routes.allowed(lease, s->lease.preferred);
        if (!oldPreferredAllowed) {
            s->winner = 0;
            s->validating = false;
            const auto candidates = std::exchange(s->candidates, {});
            for (const auto tid : candidates)
                closeTunnel(tid, "lease_changed");
            s->tried.clear();
            s->lease = std::move(lease);
            return launch(s);
        }
    }
    s->lease = std::move(lease);
    winner->second->lease = s->lease;
    s->validating = false;
    establish(s, winner->second);
}

void ProxyRelay::State::reject(const std::shared_ptr<Session> &s, const std::string &error, int status) {
    const auto client = s->client;
    const auto elapsed = now() - s->start;
    // Every route was already paused before this request dialed anything: that is another
    // consecutive failure of the route it preferred, so the fleet's own threshold can act on it
    // instead of waiting out the pause. A request that did dial keeps its blame on route_failed.
    const auto blamed = error == "routes_unavailable" && s->attempted.empty() ? s->lease.preferred : std::string();
    emit("tunnel_rejected", s->lease, blamed, s->authority, elapsed, error);
    span("connect", s->lease, {}, elapsed, error, s->attempted.size());
    ++metrics.rejected;
    metrics.rejections.add(error);
    if (error == "setup_timeout")
        for (const auto id : s->candidates) {
            const auto it = tunnels.find(id);
            if (it == tunnels.end() || it->second->ready)
                continue;
            const auto t = it->second;
            if (!std::exchange(t->setupFinished, true))
                ++(t->warmAttempt ? metrics.background : metrics.foreground).cancelled;
            // A dial cut off before it used the timeout it was given says nothing about the proxy;
            // only one that ran out of its own time is evidence against it.
            if (exhausted(*t))
                failure(t, "connect_timeout");
            else
                closeTunnel(id, "setup_timeout");
        }
    finishSession(s->id, error);
    // No Client write started after takeover, so this rejection is the only response.
    if (!client->closed)
        client->fail(status, error);
}

void ProxyRelay::State::finishSession(std::uint64_t id, const std::string &error, bool routeFailure) {
    const auto it = sessions.find(id);
    if (it == sessions.end())
        return;
    const auto s = it->second;
    sessions.erase(it);
    s->timer.cancel();
    s->backup.cancel();
    ++s->revision;
    s->client->cancel = {};
    ++metrics.completed;
    const auto reason = error.empty() ? std::string("clean_eof") : error;
    metrics.closes.add(reason);
    if (error.empty())
        ++metrics.cleanClosed;
    else if (error == "client_cancelled")
        ++metrics.cancelled;
    else if (error == "shutdown")
        ++metrics.shutdownSessions;
    else {
        ++metrics.sessionFailures;
        ++metrics.failed;
        metrics.errors.add(error);
    }
    const auto winner = tunnels.find(s->winner);
    if (s->established && winner != tunnels.end()) {
        const auto t = winner->second;
        emit("tunnel_closed", s->lease, t->claim.proxy, s->authority, t->readyAt - t->started, error, s->warm,
             s->bytesUp, s->bytesDown);
        span("session", s->lease, t->claim.proxy, now() - s->start, error, s->attempted.size());
        if (routeFailure)
            failure(t, error);
    }
    const auto candidates = s->candidates;
    for (const auto tid : candidates)
        closeTunnel(tid);
    if (s->established || error == "shutdown" || error == "client_cancelled")
        s->client->close();
    if (!stopped)
        reconcile();
}
} // namespace anydrip
