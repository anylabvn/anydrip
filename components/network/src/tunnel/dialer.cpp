#include "state.hpp"

namespace anydrip {
namespace {
void relinquish(tcp::socket &socket) {
    if (!socket.is_open())
        return;
    asio::error_code ec;
    socket.cancel(ec);
    socket.release(ec); // libcurl owns and closes this native descriptor.
}

tcp protocolOf(curl_socket_t fd) {
    sockaddr_storage address{};
#ifdef _WIN32
    int size = sizeof(address);
#else
    socklen_t size = sizeof(address);
#endif
    return getsockname(fd, reinterpret_cast<sockaddr *>(&address), &size) == 0 && address.ss_family == AF_INET6
               ? tcp::v6()
               : tcp::v4();
}
constexpr long receiveBuffer = 16384; // curl's own window for a CONNECT reply
} // namespace

ProxyRelay::State::Tunnel::~Tunnel() {
    retry.cancel();
    relinquish(socket);
    if (easy)
        curl_easy_cleanup(easy);
}

std::shared_ptr<ProxyRelay::State::Tunnel> ProxyRelay::State::open(
    const RouteLease &lease, const std::string &proxy, const std::string &authority,
    const std::string &destination, std::uint64_t session, int timeoutMs) {
    // Every session may race `parallel` dials next to the standby pool.
    const auto ceiling = activeLimit() * std::size_t(cfg.parallel) + std::size_t(cfg.standbyTotal);
    if (stopped || (draining && !session) || timeoutMs <= 0 || tunnels.size() >= ceiling || !asyncDns())
        return {};
    auto claim = routes.claim(lease, proxy, authority);
    if (!claim)
        return {};
    auto t = std::make_shared<Tunnel>(io, ++sequence);
    t->session = session;
    t->warmAttempt = session == 0;
    t->claim = std::move(*claim);
    t->lease = lease;
    if (!session) {
        t->lease.request.clear();
        t->lease.trace.clear();
    }
    t->authority = authority;
    t->destination = destination;
    t->started = now();
    t->dialMs = timeoutMs;
    t->easy = curl_easy_init();
    if (!t->easy) {
        routes.release(t->claim);
        return {};
    }
    const auto url = "http://" + authority + "/";
    const auto easy = t->easy;
    curl_easy_setopt(easy, CURLOPT_URL, url.c_str());
    curl_easy_setopt(easy, CURLOPT_PROTOCOLS_STR, "http");
    curl_easy_setopt(easy, CURLOPT_PROXY, proxy.c_str());
    curl_easy_setopt(easy, CURLOPT_NOPROXY, "");
    curl_easy_setopt(easy, CURLOPT_PROXYAUTH, long(CURLAUTH_ANY));
    curl_easy_setopt(easy, CURLOPT_HTTPPROXYTUNNEL, 1L);
    curl_easy_setopt(easy, CURLOPT_CONNECT_ONLY, 1L);
    curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT_MS, long(timeoutMs));
    curl_easy_setopt(easy, CURLOPT_TIMEOUT_MS, long(timeoutMs));
    curl_easy_setopt(easy, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(easy, CURLOPT_BUFFERSIZE, receiveBuffer);
    curl_easy_setopt(easy, CURLOPT_FRESH_CONNECT, 1L);
    if (const auto shared = loop.share())
        curl_easy_setopt(easy, CURLOPT_SHARE, shared);
    tunnels[t->id] = t;
    ++(t->warmAttempt ? metrics.background : metrics.foreground).attempts;
    if (!loop.add(easy, [weak = weak_from_this(), id = t->id](CURLcode code) {
            if (auto self = weak.lock(); self && !self->stopped)
                self->dialed(id, code);
        })) {
        closeTunnel(t->id, "local_capacity");
        return {};
    }
    return t;
}

void ProxyRelay::State::dialed(std::uint64_t id, CURLcode code) {
    const auto it = tunnels.find(id);
    if (it == tunnels.end() || it->second->ready)
        return;
    const auto t = it->second;
    if (draining && !t->session)
        return closeTunnel(id, "shutdown");
    routes.settle(t->claim);
    if (code == CURLE_OK) {
        curl_socket_t fd = CURL_SOCKET_BAD;
        curl_easy_getinfo(t->easy, CURLINFO_ACTIVESOCKET, &fd);
        if (fd != CURL_SOCKET_BAD) {
            loop.forget(fd);
            asio::error_code ec;
            t->socket.assign(protocolOf(fd), fd, ec);
            if (!ec)
                t->socket.non_blocking(true, ec);
        }
        if (fd == CURL_SOCKET_BAD || !t->socket.is_open())
            code = CURLE_COULDNT_CONNECT;
    }
    auto &dials = t->warmAttempt ? metrics.background : metrics.foreground;
    t->setupFinished = true;
    if (code != CURLE_OK) {
        const auto owner = t->session;
        // A timeout with a shortened timeout is the session budget ending the dial, not the proxy
        // failing it: the route keeps its record.
        if (code == CURLE_OPERATION_TIMEDOUT && t->dialMs < cfg.connectMs) {
            ++dials.cancelled;
            closeTunnel(id, "setup_timeout");
        } else {
            // Never expose curl's diagnostic text: it can contain proxy credentials.
            const auto error = code == CURLE_OPERATION_TIMEDOUT      ? "connect_timeout"
                               : code == CURLE_COULDNT_RESOLVE_PROXY ? "proxy_resolve_failed"
                               : code == CURLE_COULDNT_CONNECT       ? "proxy_connect_failed"
                                                                     : "connect_failed";
            ++dials.failed;
            failure(t, error);
            closeTunnel(id);
        }
        if (!owner)
            return reconcile();
        if (const auto s = sessions.find(owner); s != sessions.end())
            launch(s->second, true);
        return;
    }
    t->ready = true;
    t->readyAt = now();
    const auto elapsed = t->readyAt - t->started;
    routes.ready(t->claim, t->started, elapsed);
    ++dials.ready;
    if (const auto d = destinations.find(t->destination); d != destinations.end()) {
        const double weight = cfg.latencyWeightPercent / 100.0;
        auto &setup = d->second.setupMs;
        setup = setup == 0 ? double(elapsed) : setup * (1 - weight) + double(elapsed) * weight;
    }
    emit("route_ready", t->lease, t->claim.proxy, t->authority, elapsed, {}, t->warmAttempt);
    if (t->session) {
        const auto s = sessions.find(t->session);
        if (s != sessions.end() && !s->second->winner)
            return choose(s->second, t, false);
        if (s != sessions.end() && !s->second->established)
            return;
        t->session = 0;
    }
    validateWarm(t);
}

bool ProxyRelay::State::exhausted(const Tunnel &t) const {
    // The dial must have been allowed the full connect timeout, and must have used it. A shorter
    // timeout means the session budget ended it, not the proxy.
    return t.dialMs >= cfg.connectMs && now() - t.started >= Tick(t.dialMs);
}

void ProxyRelay::State::failure(const std::shared_ptr<Tunnel> &t, const std::string &error) {
    // A standby dial carries no request: the supply owns proxy health, and pausing the route
    // here would make the next real request pay for a speculative dial.
    if (t->session)
        routes.failed(t->claim, error);
    ++metrics.routeTrips;
    const auto elapsed = now() - t->started;
    emit("route_failed", t->lease, t->claim.proxy, t->authority, elapsed, error, !t->session);
    if (t->session)
        span("dial", t->lease, t->claim.proxy, elapsed, error, 0);
    if (const auto d = destinations.find(t->destination); d != destinations.end())
        d->second.nextRefill = std::max(d->second.nextRefill, now() + cfg.refillMs);
}

// A standby tunnel that no longer passes the liveness check: expired or closed by the far side.
// Nothing was carried on it, so it is replaced, not blamed: warmth is an optimization of a route that is
// still healthy, and pausing that route would make the next request pay for the proxy's idle policy.
void ProxyRelay::State::retireDead(const std::shared_ptr<Tunnel> &t) {
    const bool expired = now() - t->readyAt >= cfg.standbyTtlMs;
    closeTunnel(t->id, expired ? "ttl" : "warm_closed");
}

void ProxyRelay::State::closeTunnel(std::uint64_t id, const std::string &cause) {
    const auto it = tunnels.find(id);
    if (it == tunnels.end())
        return;
    const auto t = it->second;
    tunnels.erase(it);
    if (!t->setupFinished) {
        t->setupFinished = true;
        auto &dials = t->warmAttempt ? metrics.background : metrics.foreground;
        ++(cause == "local_capacity" ? dials.failed : dials.cancelled);
    }
    if (t->session)
        if (const auto s = sessions.find(t->session); s != sessions.end())
            s->second->candidates.erase(id);
    t->retry.cancel();
    asio::error_code socketEc;
    if (t->socket.is_open())
        t->socket.cancel(socketEc);
    routes.release(t->claim);
    if (t->easy) {
        loop.remove(t->easy);
        curl_easy_cleanup(std::exchange(t->easy, nullptr));
    }
    if (t->socket.is_open())
        t->socket.close(socketEc);
    if (!cause.empty() && !t->session) {
        ++metrics.retired;
        metrics.retirements.add(cause);
        if (cause == "shutdown" && !t->ready)
            emit("route_cancelled", t->lease, t->claim.proxy, t->authority, now() - t->started, "shutdown", true);
    }
}
} // namespace anydrip
