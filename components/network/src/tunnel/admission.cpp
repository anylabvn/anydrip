#include "state.hpp"
#include "address.hpp"

namespace anydrip {
namespace {
// Header size bound for the single Basic credential this relay accepts.
constexpr std::size_t authorizationLimit = 4096;
} // namespace

void ProxyRelay::State::serve(Peer peer, std::string tail) {
    ++metrics.requests;
    peer->timer.cancel();
    peer->ready = {};
    peer->tunnel = {};
    auto deny = [&](const std::string &error, int status) {
        ++metrics.rejected;
        metrics.rejections.add(error);
        if (error != "shutdown") {
            ++metrics.failed;
            metrics.errors.add(error);
        }
        emit("tunnel_rejected", {}, {}, {}, 0, error);
        peer->fail(status, error);
    };
    if (draining || stopped)
        return deny("shutdown", 503);
    asio::error_code ec;
    const auto remote = peer->socket.remote_endpoint(ec);
    if (ec || !remote.address().is_loopback())
        return deny("loopback_required", 403);
    bool browser = false, framed = false;
    int credentials = 0;
    for (const auto &[key, value] : peer->headers) {
        const auto name = lower(key);
        browser |= name == "origin" || name.starts_with("sec-fetch-");
        framed |= name == "transfer-encoding" || (name == "content-length" && trim(value) != "0");
        credentials += name == "proxy-authorization";
    }
    if (peer->method != "CONNECT" || browser || framed)
        return deny("connect_required", 403);
    auto authorization = header(peer->headers, "proxy-authorization");
    if (credentials != 1 || authorization.size() > authorizationLimit || !authorization.starts_with("Basic ") ||
        authorization.size() <= 6)
        return deny("proxy_auth_required", 407);
    const auto local = peer->socket.local_endpoint(ec);
    auto authority = tunnel::parseAuthority(peer->url, ec ? 0 : local.port());
    if (!authority || !resolve)
        return deny("invalid_target", 400);
    // A synchronous resolver could not uphold the setup deadline on the IO thread.
    if (!asyncDns())
        return deny("asyn_dns_required", 503);
    if (sessions.size() >= activeLimit() || tail.size() > tunnelChunk)
        return deny("local_capacity", 503);
    auto s = std::make_shared<Session>(io, ++sequence, peer);
    s->authority = std::move(*authority);
    s->authorization = std::move(authorization);
    s->deadline = s->start + cfg.budgetMs;
    std::copy(tail.begin(), tail.end(), s->up.begin());
    s->upSize = tail.size();
    sessions.emplace(s->id, s);
    metrics.peakSessions = std::max(metrics.peakSessions, Tick(sessions.size()));
    peer->cancel = [weak = weak_from_this(), id = s->id] {
        if (auto self = weak.lock())
            self->finishSession(id, "client_cancelled");
    };
    s->timer.expires_after(std::chrono::milliseconds(cfg.budgetMs));
    s->timer.async_wait([weak = weak_from_this(), id = s->id](auto error) {
        if (auto self = weak.lock(); self && !error)
            if (const auto it = self->sessions.find(id); it != self->sessions.end())
                self->reject(it->second, "setup_timeout");
    });
    readClient(s);
    resolveSession(s);
}
} // namespace anydrip
