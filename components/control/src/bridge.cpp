#include "context.hpp"

// The bridge authenticates calls coming back from 9Router for one fleet, builds the ordered member
// pool for this request and hands the exchange to the output relay.
namespace anydrip {
namespace {
constexpr std::string_view bridgePrefix = "/bridge/", memberScope = "member-", leasePrefix = "fleet-";
constexpr std::size_t maxBasicHeader = 1024; // our own user name and secret are far shorter
constexpr Tick msPerSecond = 1000;
constexpr int routeMissing = 404, forbidden = 403, unavailable = 503;

bool sameSecret(const std::string &a, const std::string &b) {
    std::size_t diff = a.size() ^ b.size();
    for (std::size_t i = 0; i < b.size(); ++i)
        diff |= static_cast<unsigned char>(b[i]) ^ static_cast<unsigned char>(i < a.size() ? a[i] : 0);
    return diff == 0;
}

int base64Value(char c) {
    static constexpr auto table = [] {
        std::array<signed char, 256> values{};
        values.fill(-1);
        constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i)
            values[static_cast<unsigned char>(alphabet[i])] = static_cast<signed char>(i);
        return values;
    }();
    return table[static_cast<unsigned char>(c)];
}

// Splits a Basic credential into its user name and password.
bool basicCredentials(const std::string &authorization, std::string &user, std::string &password) {
    if (!authorization.starts_with("Basic ") || authorization.size() > maxBasicHeader)
        return false;
    std::string decoded;
    unsigned buffer = 0;
    int bits = 0;
    for (const char c : std::string_view(authorization).substr(6)) {
        if (c == '=')
            break;
        const int value = base64Value(c);
        if (value < 0)
            return false;
        buffer = (buffer << 6) | unsigned(value);
        if ((bits += 6) >= 8) {
            bits -= 8;
            decoded.push_back(char((buffer >> bits) & 0xff));
        }
    }
    const auto colon = decoded.find(':');
    if (colon == std::string::npos)
        return false;
    user = decoded.substr(0, colon);
    password = decoded.substr(colon + 1);
    return true;
}

struct Incoming {
    std::string fleet, suffix; // suffix: API path below /v1
    bool versioned = false;
};

bool parsePath(const std::string &method, const std::string &url, Incoming &out) {
    const auto slash = url.find('/', bridgePrefix.size());
    if (slash == std::string::npos)
        return false;
    out.fleet = url.substr(bridgePrefix.size(), slash - bridgePrefix.size());
    out.suffix = url.substr(slash);
    out.versioned = out.suffix.starts_with("/v1/");
    if (out.versioned)
        out.suffix.erase(0, 3);
    static constexpr std::string_view posts[] = {"/chat/completions", "/responses", "/messages",
                                                 "/messages/count_tokens", "/embeddings"};
    const bool post = std::find(std::begin(posts), std::end(posts), std::string_view(out.suffix)) != std::end(posts);
    return !out.fleet.empty() && ((method == "GET" && out.suffix == "/models") || (method == "POST" && post));
}

std::string selectRoute(ControlContext &c, const Fleet &fleet, const std::vector<std::string> &routes) {
    if (fleet.proxyMode == "round-robin")
        return routes[c.turns[fleet.id]++ % routes.size()];
    if (fleet.proxyMode == "random") {
        static std::mt19937 random(std::random_device{}());
        return routes[std::uniform_int_distribution<std::size_t>(0, routes.size() - 1)(random)];
    }
    return routes.front();
}

OutputTarget targetFor(const FleetState &state) {
    const auto &fleet = state.fleet;
    OutputTarget target;
    target.requestId = uid();
    target.fleet = fleet.id;
    target.provider = fleet.name;
    target.proxyRequired = !fleet.direct();
    for (const auto &model : fleet.models)
        target.inputModels.push_back(fleet.name + "/" + model);
    return target;
}

// Members that may serve right now, best first: a fresh member is proven before the ones already
// verified, then healthier members come first. Paused, cooling, broken and standby members are out.
// With proveBeforeServing, only a member that answered its own probe serves client traffic.
// Among equally healthy members the least busy one wins, then the clearly faster one, and a
// per-fleet turn spreads sequential traffic across the pool instead of pinning it to one member.
std::vector<const Member *> candidatesFor(ControlContext &c, const FleetState &state, Tick at,
                                          bool proveRequired) {
    const auto &fleet = state.fleet;
    std::vector<const Member *> pool;
    for (const auto &member : state.members) {
        if (!member.active() || member.standby || member.retiring || !member.failure.empty())
            continue;
        if (proveRequired && !member.verified)
            continue;
        if (member.health.circuit == "paused")
            continue;
        if (member.health.circuit == "cooldown" && member.health.until > at)
            continue;
        // Its exit spent the day's (or the hour's) request budget: any call would be refused.
        if (c.reconciler->budgetExhausted(member.id))
            continue;
        // A member with no route (its proxy cooled, quarantined or blocked) is out of rotation.
        if (!fleet.direct() && c.reconciler->routes(member.id).empty())
            continue;
        pool.push_back(&member);
    }
    if (pool.size() < 2)
        return pool;
    struct Ranked {
        const Member *member;
        std::size_t inflight;
        Tick latencyBucket;
        std::size_t rotated;
    };
    const std::size_t turn = c.turns["members:" + fleet.id]++;
    std::vector<Ranked> ranked;
    ranked.reserve(pool.size());
    std::vector<double> averages(pool.size());
    double fastest = 0;
    for (std::size_t i = 0; i < pool.size(); ++i) {
        const double average = c.reconciler->latency(pool[i]->id);
        averages[i] = average;
        if (average > 0 && (fastest == 0 || average < fastest))
            fastest = average;
    }
    for (std::size_t i = 0; i < pool.size(); ++i) {
        const auto *m = pool[i];
        const auto found = c.inflight.find(m->id);
        const std::size_t inflight = found == c.inflight.end() ? 0 : found->second;
        const double average = averages[i];
        // Only a member clearly slower than the fastest (2x + 100 ms) loses its turn; ordinary
        // loopback jitter must not pin traffic to one member.
        const Tick bucket = average <= 0 || fastest <= 0 ? Tick(0)
                                                         : average > fastest * 2.0 + 100.0 ? Tick(1) : Tick(0);
        const std::size_t rotated = (i + pool.size() - (turn % pool.size())) % pool.size();
        ranked.push_back({m, inflight, bucket, rotated});
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked &a, const Ranked &b) {
        if (a.member->verified != b.member->verified)
            return !a.member->verified;
        if (a.member->health.consecutive != b.member->health.consecutive)
            return a.member->health.consecutive < b.member->health.consecutive;
        if (a.member->health.failures != b.member->health.failures)
            return a.member->health.failures < b.member->health.failures;
        if (a.inflight != b.inflight)
            return a.inflight < b.inflight;
        if (a.latencyBucket != b.latencyBucket)
            return a.latencyBucket < b.latencyBucket;
        return a.rotated < b.rotated;
    });
    for (std::size_t i = 0; i < ranked.size(); ++i)
        pool[i] = ranked[i].member;
    return pool;
}

// Runs on the control thread; every exit hands the client back to the IO thread.
void admit(ControlContext &c, const std::weak_ptr<Client> &weak, const Incoming &incoming) {
    const Tick started = now();
    const auto peer = weak.lock();
    if (!peer)
        return;
    const auto probeId = header(peer->headers, "x-anydrip-probe");
    auto reject = [&](OutputTarget target, const std::string &reason, int status, Tick retryMs = 0) {
        const auto probe = probeId;
        asio::post(c.io, [&c, weak, target = std::move(target), reason, status, retryMs, probe, flag = c.alive] {
            auto client = weak.lock();
            if (!client || !*flag)
                return;
            OutputDone done;
            if (!probe.empty()) {
                done = [&c, probe, flag](const OutputOutcome &outcome) {
                    if (!*flag)
                        return;
                    c.post([&c, probe, outcome] {
                        auto result = outcome;
                        result.member = probe;
                        result.probe = true;
                        c.reconciler->outcome(probe, result);
                    });
                };
            }
            c.gateway.reject(client, target, reason, status, retryMs, std::move(done));
        });
    };
    const auto *state = c.reconciler->fleet(incoming.fleet);
    if (!state || state->removing) {
        reject({}, "unauthorized", forbidden);
        return;
    }
    const auto &fleet = state->fleet;
    const bool anthropic = fleet.kind == "anthropic-compatible";
    const auto presented = header(peer->headers, anthropic ? "x-api-key" : "authorization");
    if (state->credential.empty() ||
        !sameSecret(presented, anthropic ? state->credential : "Bearer " + state->credential)) {
        reject({}, "unauthorized", forbidden);
        return;
    }
    auto target = targetFor(*state);
    if (!incoming.versioned && !anthropic) {
        reject(target, "route", routeMissing);
        return;
    }
    const bool models = incoming.suffix == "/models";
    if (!fleet.enabled && !models) {
        reject(target, "provider_disabled", unavailable);
        return;
    }
    const Tick at = epoch();
    // A probe names the member it wants to prove (a successor first); ordinary traffic takes the pool.
    // With proveBeforeServing, unproven members never see client traffic, only their own probe.
    const bool proveRequired = state->fleet.recovery(c.reconciler->defaults()).proveBeforeServing;
    if (!probeId.empty())
        target.timeoutMs = Tick(std::max(1, c.probeTimeoutSec)) * msPerSecond;
    // 9Router asks the bridge for a provider's model list; the fleet already declares it. Answering
    // here keeps the list exact and never calls the upstream just to list models, which would loop
    // when the upstream is the same 9Router. A probe still goes to the upstream to prove the path.
    if (models && probeId.empty()) {
        J list = J::array();
        for (const auto &model : fleet.models)
            list.push_back({{"id", model}, {"object", "model"}, {"owned_by", fleet.name}});
        const auto body = dump(J{{"object", "list"}, {"data", list}});
        asio::post(c.io, [&c, weak, body = std::move(body), flag = c.alive] {
            if (auto client = weak.lock(); client && *flag)
                client->reply(200, body);
        });
        return;
    }
    std::vector<const Member *> pool;
    if (!probeId.empty()) {
        for (const auto &member : state->members)
            if (member.id == probeId && !member.retiring && member.failure.empty() &&
                member.health.circuit == "closed" &&
                (fleet.direct() || fleet.perRequest() || !member.proxy.empty()))
                pool.push_back(&member);
        if (pool.empty())
            return reject(target, "provider_unavailable", unavailable);
    } else {
        pool = candidatesFor(c, *state, at, proveRequired);
    }
    if (pool.empty()) {
        bool active = false, proxy = false, paused = false, broken = false, proving = false, route = false;
        Tick soonest = 0;
        for (const auto &member : state->members) {
            if (!member.active() || member.standby || member.retiring)
                continue;
            active = true;
            if (!fleet.direct() && !fleet.perRequest() && member.proxy.empty())
                continue;
            proxy = true;
            if (!fleet.direct() && c.reconciler->routes(member.id).empty())
                route = true;
            if (!member.failure.empty()) {
                broken = true;
                continue;
            }
            if (proveRequired && !member.verified) {
                proving = true;
                continue;
            }
            if (member.health.circuit == "paused") {
                paused = true;
                continue;
            }
            if (member.health.circuit == "cooldown" && member.health.until > at)
                soonest = soonest ? std::min(soonest, member.health.until) : member.health.until;
        }
        if (!active)
            return reject(target, "provider_unavailable", unavailable);
        if (!proxy)
            return reject(target, "proxy_unavailable", unavailable);
        if (soonest > at)
            return reject(target, "provider_cooldown", unavailable, soonest - at);
        if (paused || broken)
            return reject(target, broken && !paused ? "provider_unavailable" : "provider_paused", unavailable);
        if (proving)
            return reject(target, "provider_proving", unavailable);
        if (route)
            return reject(target, "proxy_unavailable", unavailable);
        return reject(target, "provider_unavailable", unavailable);
    }
    const auto cap = std::size_t(std::max(1, c.candidatesPerRequest));
    const auto auth =
        anthropic ? OutputCandidate::Auth::ApiKey : OutputCandidate::Auth::Bearer;
    std::vector<std::string> leases;
    bool missingRoute = false;
    for (const auto *member : pool) {
        if (target.candidates.size() >= cap)
            break;
        const auto &key = c.reconciler->key(member->id);
        if (!fleet.noAuth() && key.empty())
            continue; // a member without its upstream key cannot serve
        OutputCandidate candidate;
        candidate.member = member->id;
        candidate.url = fleet.baseUrl + incoming.suffix;
        candidate.auth = fleet.noAuth() ? OutputCandidate::Auth::None : auth;
        candidate.credential = key;
        candidate.identity = {{fleet.clientHeader, member->clientId}, {fleet.machineHeader, member->machineId}};
        candidate.userAgent = fleet.userAgent;
        candidate.proxy = member->proxy;
        if (!fleet.direct()) {
            const auto &routes = c.reconciler->routes(member->id);
            if (routes.empty()) {
                missingRoute = true;
                continue;
            }
            const auto route = selectRoute(c, fleet, routes);
            candidate.proxy = route;
            const auto lease = std::string(leasePrefix) + fleet.id + "." + std::to_string(state->revision) + "." +
                               target.requestId + "." + member->id;
            candidate.transportProxy = "http://" + lease + ":" + c.relaySecret + "@127.0.0.1:" +
                                       std::to_string(c.opt.admin);
            c.leases[lease] = {member->id, route, "", now() + c.providerCallTimeoutSec * msPerSecond};
            if (fleet.perRequest())
                c.reconciler->used(member->id, route);
            leases.push_back(lease);
        }
        target.candidates.push_back(std::move(candidate));
    }
    if (target.candidates.empty()) {
        for (const auto &lease : leases)
            c.leases.erase(lease);
        return reject(target, missingRoute ? "proxy_unavailable" : "provider_unavailable", unavailable);
    }
    c.selectionLatency.record(now() - started);
    const auto primary = target.candidates.front().member;
    const bool probe = !probeId.empty();
    ++c.inflight[primary];
    asio::post(c.io, [&c, weak, target = std::move(target), leases = std::move(leases), primary, probe, flag = c.alive] {
        // Shutdown: join() clears the flag and then destroys the control context with its lease and
        // inflight maps; those maps belong to the control thread, so the IO thread must not touch
        // them here, and a posted release would be dropped by the same flag.
        if (!*flag)
            return;
        auto release = [&c, leases, primary] {
            c.post([&c, leases, primary] {
                for (const auto &lease : leases)
                    c.leases.erase(lease);
                if (const auto it = c.inflight.find(primary); it != c.inflight.end() && --it->second <= 0)
                    c.inflight.erase(it);
            });
        };
        const auto client = weak.lock();
        if (!client) {
            release();
            return;
        }
        const auto correlation = c.gateway.forward(
            client, target, [&c, leases, primary, probe, flag](const OutputOutcome &outcome) {
                if (*flag)
                    c.post([&c, leases, primary, outcome, probe] {
                        for (const auto &lease : leases)
                            c.leases.erase(lease);
                        if (const auto it = c.inflight.find(primary); it != c.inflight.end() && --it->second <= 0)
                            c.inflight.erase(it);
                        auto result = outcome;
                        if (probe)
                            result.probe = true;
                        c.reconciler->outcome(result.member, result);
                    });
            });
        // Queued before any CONNECT for this exchange can be resolved (single control thread).
        if (!leases.empty())
            c.post([&c, leases, trace = correlation.trace] {
                for (const auto &lease : leases)
                    if (const auto found = c.leases.find(lease); found != c.leases.end())
                        found->second.trace = trace;
            });
    });
}

RouteLease leaseFor(ControlContext &c, const std::string &authorization, const std::string &authority) {
    RouteLease lease;
    lease.denied = "unauthorized";
    std::string user, password;
    if (!basicCredentials(authorization, user, password) || !user.starts_with(leasePrefix))
        return lease;
    const std::string_view body = std::string_view(user).substr(leasePrefix.size());
    const auto first = body.find('.');
    if (first == std::string_view::npos) {
        // Fleet-level credential: a built-in provider reaches the fleet through its proxy pool.
        // Each CONNECT picks a member and tunnels through that member's proxy.
        const auto fleetId = std::string(body);
        const auto *state = c.reconciler->fleet(fleetId);
        if (!state || state->removing || state->credential.empty() || !sameSecret(password, state->credential))
            return lease;
        const auto &fleet = state->fleet;
        if (!fleet.enabled) {
            lease.denied = "provider_disabled";
            return lease;
        }
        if (lower(authority) != c.reconciler->authority(fleetId)) {
            lease.denied = "route";
            return lease;
        }
        const bool proveRequired = fleet.recovery(c.reconciler->defaults()).proveBeforeServing;
        const auto pool = candidatesFor(c, *state, epoch(), proveRequired);
        if (pool.empty()) {
            bool active = false, route = false;
            for (const auto &member : state->members) {
                if (!member.active() || member.standby || member.retiring)
                    continue;
                active = true;
                route |= fleet.direct() || !c.reconciler->routes(member.id).empty();
            }
            lease.denied = active && !route ? "proxy_unavailable" : "provider_unavailable";
            return lease;
        }
        std::vector<std::string> routes;
        if (fleet.perRequest()) {
            // Every member shares the same per-request route list; rotate it once per CONNECT.
            const auto &shared = c.reconciler->routes(pool.front()->id);
            if (!shared.empty()) {
                const auto route = selectRoute(c, fleet, shared);
                routes = shared;
                if (const auto found = std::find(routes.begin(), routes.end(), route); found != routes.end())
                    std::rotate(routes.begin(), found, routes.end());
            }
        } else {
            for (const auto *member : pool) {
                const auto &memberRoutes = c.reconciler->routes(member->id);
                if (memberRoutes.empty())
                    continue;
                const auto route = selectRoute(c, fleet, memberRoutes);
                if (std::find(routes.begin(), routes.end(), route) == routes.end())
                    routes.push_back(route);
            }
        }
        if (routes.empty()) {
            lease.denied = "proxy_unavailable";
            return lease;
        }
        lease.denied.clear();
        lease.scope = std::string(leasePrefix) + fleetId;
        lease.generation = std::to_string(state->revision);
        lease.routes = std::move(routes);
        lease.preferred = lease.routes.front();
        lease.rotate = true;
        lease.exclusive = fleet.exclusive();
        lease.fleet = fleetId;
        lease.provider = pool.front()->id;
        return lease;
    }
    if (!sameSecret(password, c.relaySecret))
        return lease;
    const auto second = body.find('.', first + 1);
    const auto third = second == std::string_view::npos ? second : body.find('.', second + 1);
    if (third == std::string_view::npos)
        return lease;
    const auto fleetId = std::string(body.substr(0, first));
    const auto revision = std::string(body.substr(first + 1, second - first - 1));
    const auto requestId = std::string(body.substr(second + 1, third - second - 1));
    const auto memberId = std::string(body.substr(third + 1));
    const auto active = c.leases.find(user);
    if (active != c.leases.end() && active->second.member != memberId)
        return lease;
    const auto ref = c.reconciler->find(memberId);
    if (!ref || ref.fleet->fleet.id != fleetId || std::to_string(ref.fleet->revision) != revision ||
        lower(authority) != c.reconciler->authority(ref.fleet->fleet.id))
        return lease;
    const auto &fleet = ref.fleet->fleet;
    lease.routes = c.reconciler->routes(memberId);
    if (lease.routes.empty()) {
        lease.denied = "proxy_unavailable";
        return lease;
    }
    lease.denied.clear();
    lease.scope = std::string(memberScope) + memberId;
    lease.generation = revision;
    lease.preferred = active != c.leases.end() ? active->second.preferred : ref.member->proxy;
    if (const auto found = std::find(lease.routes.begin(), lease.routes.end(), lease.preferred);
        found != lease.routes.end())
        std::rotate(lease.routes.begin(), found, found + 1);
    else
        lease.preferred = lease.routes.front();
    if (active != c.leases.end()) {
        lease.request = requestId;
        lease.trace = active->second.trace;
    }
    lease.exclusive = fleet.exclusive();
    lease.preemptWarm = fleet.exclusive();
    lease.rotate = fleet.perRequest();
    lease.fleet = fleet.id;
    lease.provider = memberId;
    return lease;
}
} // namespace

void serveBridge(ControlContext &c, Peer client) {
    Incoming incoming;
    if (!parsePath(client->method, client->url, incoming)) {
        c.gateway.reject(client, {}, "route", routeMissing);
        return;
    }
    // The control thread replaces `settings`; read it there and apply the deadline on the IO
    // thread with that value, so a saved setting never races with this connection.
    c.post([&c, peer = std::weak_ptr<Client>(client), incoming] {
        const auto seconds = c.providerCallTimeoutSec;
        asio::post(c.io, [peer, seconds, flag = c.alive] {
            if (auto client = peer.lock(); client && *flag)
                client->expire(seconds);
        });
        admit(c, peer, incoming);
    });
}

void resolveRoute(ControlContext &c, std::string authorization, std::string authority, LeaseReady ready) {
    c.post([&c, authorization = std::move(authorization), authority = std::move(authority),
            ready = std::move(ready)] {
        auto lease = leaseFor(c, authorization, authority);
        asio::post(c.io, [lease = std::move(lease), ready, flag = c.alive]() mutable {
            if (*flag)
                ready(std::move(lease));
        });
    });
}

std::string memberForRoute(ControlContext &c, const std::string &fleetId, const std::string &proxy) {
    const auto *state = c.reconciler->fleet(fleetId);
    if (!state)
        return "";
    for (const auto &member : state->members) {
        const auto &routes = c.reconciler->routes(member.id);
        if (std::find(routes.begin(), routes.end(), proxy) != routes.end())
            return member.id;
    }
    for (const auto &member : state->members)
        if (member.active())
            return member.id;
    return "";
}

void relayEvent(ControlContext &c, J event) {
    const auto kind = str(event, "event"), scope = str(event, "scope");
    if (kind == "tunnel_open" && !str(event, "request").empty())
        c.gateway.route(str(event, "request"), str(event, "proxy"));
    c.post([&c, event = std::move(event), kind, scope]() mutable {
        const auto proxy = str(event, "proxy"), error = str(event, "error");
        std::string member = scope.starts_with(memberScope) ? scope.substr(memberScope.size()) : "";
        std::string fleetId;
        if (!member.empty()) {
            if (const auto ref = c.reconciler->find(member))
                fleetId = ref.fleet->fleet.id;
        } else if (scope.starts_with(leasePrefix)) {
            fleetId = scope.substr(leasePrefix.size());
            member = memberForRoute(c, fleetId, proxy);
        }
        // Only failures to reach or use the proxy itself; an idle tunnel closing proves nothing.
        static const std::set<std::string> definite = {"proxy_resolve_failed", "proxy_connect_failed",
                                                       "connect_timeout", "connect_failed"};
        // A standby or parked dial carries no request: its failure says nothing about the proxy's
        // live health, so only a foreground dial failure counts against the supply.
        if (kind == "route_failed" && definite.contains(error) && !event.value("warm", false))
            c.reconciler->routeFailed(member, proxy);
        // A request that found its only route paused is the next consecutive failure of that proxy.
        if (kind == "tunnel_rejected" && error == "routes_unavailable" && !proxy.empty())
            c.reconciler->routeFailed(member, proxy);
        if (kind == "tunnel_open") {
            c.reconciler->routeReady(proxy);
            c.reconciler->used(member, proxy);
        }
        // Keep only the safe transport fields.
        J meta = {{"provider", member},
                  {"level", kind == "route_failed" || kind == "tunnel_rejected" ? "warn" : "info"}};
        if (!fleetId.empty())
            meta["fleet"] = fleetId;
        for (auto key : {"scope", "generation", "request", "proxy", "target", "setupMs", "error", "bytesUp",
                         "bytesDown", "warm", "trace", "stage"})
            if (event.contains(key))
                meta[key] = event[key];
        c.log("tunnel", kind, std::move(meta));
    });
}
} // namespace anydrip
