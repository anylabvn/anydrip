#include "state.hpp"
#include <asio/write.hpp>

namespace anydrip {
void ProxyRelay::State::launch(const std::shared_ptr<Session> &s, bool racing) {
    if (stopped || s->established || s->winner || s->validating)
        return;
    if (now() >= s->deadline)
        return reject(s, "setup_timeout");
    for (const auto id : s->candidates) {
        const auto it = tunnels.find(id);
        if (it != tunnels.end() && it->second->ready && routes.allowed(s->lease, it->second->claim.proxy))
            return choose(s, it->second, false);
    }
    if (s->lease.preemptWarm) {
        std::vector<std::uint64_t> stale;
        for (const auto &[tid, t] : tunnels)
            if (!t->session && t->claim.scope != s->lease.scope &&
                std::find(s->lease.routes.begin(), s->lease.routes.end(), t->claim.proxy) != s->lease.routes.end())
                stale.push_back(tid);
        for (const auto id : stale)
            closeTunnel(id, "ineligible");
    }
    const auto candidates = routes.ranked(s->lease, s->authority, &metrics.cooldownSkipped);
    std::unordered_map<std::string, std::vector<std::shared_ptr<Tunnel>>> warmByProxy;
    for (const auto &[tid, t] : tunnels) {
        if (t->session || !t->ready || t->validating || t->destination != s->destination)
            continue;
        warmByProxy[t->claim.proxy].push_back(t);
    }
    auto takeWarm = [&](const std::string &proxy) {
        const auto it = warmByProxy.find(proxy);
        if (it == warmByProxy.end())
            return std::shared_ptr<Tunnel>{};
        std::vector<std::shared_ptr<Tunnel>> stale;
        std::shared_ptr<Tunnel> found;
        for (const auto &t : it->second) {
            if (cleanWarm(t)) {
                found = t;
                break;
            }
            stale.push_back(t);
        }
        for (const auto &t : stale)
            retireDead(t);
        return found;
    };
    int opening = int(s->candidates.size());
    const int limit = racing ? cfg.parallel : 1;
    auto mayTry = [&](const std::string &proxy) {
        return !s->tried.contains(proxy) &&
               (s->attempted.contains(proxy) || s->attempted.size() < std::size_t(cfg.maxAttempts));
    };
    for (const auto &proxy : candidates) {
        if (opening >= limit)
            break;
        if (!mayTry(proxy))
            continue;
        s->tried.insert(proxy);
        s->attempted.insert(proxy);
        // Warmth is a transport optimization, not a routing preference: consult the cache only
        // when this route would be attempted anyway.
        if (const auto warm = takeWarm(proxy)) {
            ++metrics.warmHits;
            warm->session = s->id;
            warm->lease = s->lease;
            s->candidates.insert(warm->id);
            return choose(s, warm, true);
        }
        const auto t = open(s->lease, proxy, s->authority, s->destination, s->id,
                            int(std::min<Tick>(cfg.connectMs, s->deadline - now())));
        if (t) {
            s->candidates.insert(t->id);
            ++opening;
        }
    }
    if (s->candidates.empty())
        return reject(s, "routes_unavailable");
    if (opening < cfg.parallel && std::any_of(candidates.begin(), candidates.end(), mayTry))
        scheduleBackup(s);
}

void ProxyRelay::State::scheduleBackup(const std::shared_ptr<Session> &s) {
    const Tick remaining = std::max<Tick>(1, s->deadline - now());
    Tick delay;
    if (cfg.backupDelayMs > 0)
        delay = std::min<Tick>(cfg.backupDelayMs, remaining);
    else {
        // Automatic: the preferred route's usual setup time, clamped, and never more than
        // one third of the budget so that every parallel slot can still be used.
        const auto measured = routes.latency(s->lease.preferred, s->authority);
        const Tick usual = measured > 0 ? Tick(measured) : cfg.backupDelayMinMs;
        delay = std::min<Tick>(std::clamp<Tick>(usual, cfg.backupDelayMinMs, cfg.backupDelayMaxMs),
                               std::max<Tick>(1, remaining / 3));
    }
    s->backup.expires_after(std::chrono::milliseconds(delay));
    s->backup.async_wait([weak = weak_from_this(), id = s->id](auto ec) {
        if (auto self = weak.lock(); self && !ec)
            if (const auto it = self->sessions.find(id); it != self->sessions.end())
                self->launch(it->second, true);
    });
}

void ProxyRelay::State::choose(const std::shared_ptr<Session> &s, const std::shared_ptr<Tunnel> &t, bool warm) {
    if (s->winner || s->established)
        return;
    s->winner = t->id;
    s->warm = warm;
    s->backup.cancel();
    if (!warm && s->tried.size() > 1)
        ++metrics.racedWins;
    resolveSession(s, true);
}

void ProxyRelay::State::parkLosers(const std::shared_ptr<Session> &s, std::uint64_t winner) {
    const auto losers = s->candidates;
    for (const auto id : losers) {
        const auto it = tunnels.find(id);
        if (id == winner || it == tunnels.end())
            continue;
        const auto loser = it->second;
        loser->session = 0;
        loser->warmAttempt = true; // a parked race dial is now a standby dial, not a request attempt
        if (!routes.allowed(s->lease, loser->claim.proxy)) {
            closeTunnel(id, "ineligible");
            continue;
        }
        routes.setExclusive(loser->claim, s->lease.exclusive);
        loser->lease = s->lease;
        loser->lease.request.clear();
        loser->lease.trace.clear();
        if (draining || !cfg.standbyMin || !cfg.standbyTotal)
            closeTunnel(id, draining ? "shutdown" : "race_loser");
        else if (loser->ready)
            validateWarm(loser);
    }
    s->candidates.clear();
    s->candidates.insert(winner);
}

void ProxyRelay::State::establish(const std::shared_ptr<Session> &s, const std::shared_ptr<Tunnel> &t) {
    if (!cleanWarm(t)) {
        s->winner = 0;
        s->candidates.erase(t->id);
        retireDead(t);
        return launch(s, true);
    }
    s->timer.cancel();
    s->backup.cancel();
    s->established = true;
    routes.setExclusive(t->claim, s->lease.exclusive);
    t->lease = s->lease;
    t->session = s->id;
    ++metrics.opened;
    routes.selected(t->claim);
    emit("tunnel_open", s->lease, t->claim.proxy, s->authority, now() - s->start, {}, s->warm);
    span("connect", s->lease, t->claim.proxy, now() - s->start, {}, s->attempted.size());
    parkLosers(s, t->id);
    static const std::string established = "HTTP/1.1 200 Connection Established\r\n\r\n";
    asio::async_write(s->client->socket, asio::buffer(established),
                      [weak = weak_from_this(), id = s->id](auto ec, std::size_t) {
                          auto self = weak.lock();
                          if (!self)
                              return;
                          const auto it = self->sessions.find(id);
                          if (it == self->sessions.end())
                              return;
                          if (ec)
                              return self->finishSession(id, "client_cancelled");
                          it->second->announced = true;
                          self->metrics.setup.record(now() - it->second->start);
                          self->pump(it->second->winner);
                      });
    reconcile();
}
} // namespace anydrip
