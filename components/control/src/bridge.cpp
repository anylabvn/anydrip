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

// Returns the user name of a Basic credential whose password is our relay secret.
std::string basicUser(const std::string &authorization, const std::string &secret) {
    if (!authorization.starts_with("Basic ") || authorization.size() > maxBasicHeader)
        return "";
    static constexpr std::string_view alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string decoded;
    unsigned buffer = 0;
    int bits = 0;
    for (const char c : std::string_view(authorization).substr(6)) {
        if (c == '=')
            break;
        const auto value = alphabet.find(c);
        if (value == std::string_view::npos)
            return "";
        buffer = (buffer << 6) | unsigned(value);
        if ((bits += 6) >= 8) {
            bits -= 8;
            decoded.push_back(char((buffer >> bits) & 0xff));
        }
    }
    const auto colon = decoded.find(':');
    if (colon == std::string::npos || !sameSecret(decoded.substr(colon + 1), secret))
        return "";
    return decoded.substr(0, colon);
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
    static const std::set<std::string> posts = {"/chat/completions", "/responses", "/messages",
                                                "/messages/count_tokens", "/embeddings"};
    return !out.fleet.empty() && ((method == "GET" && out.suffix == "/models") ||
                                   (method == "POST" && posts.contains(out.suffix)));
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
std::vector<const Member *> candidatesFor(const FleetState &state, Tick at, bool proveRequired) {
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
        if (!fleet.direct() && !fleet.perRequest() && member.proxy.empty())
            continue;
        pool.push_back(&member);
    }
    std::stable_sort(pool.begin(), pool.end(), [](const Member *a, const Member *b) {
        if (a->verified != b->verified)
            return !a->verified;
        if (a->health.consecutive != b->health.consecutive)
            return a->health.consecutive < b->health.consecutive;
        if (a->health.failures != b->health.failures)
            return a->health.failures < b->health.failures;
        return a->index < b->index;
    });
    return pool;
}

// Runs on the control thread; every exit hands the client back to the IO thread.
void admit(ControlContext &c, const std::weak_ptr<Client> &weak, const Incoming &incoming) {
    const auto peer = weak.lock();
    if (!peer)
        return;
    auto reject = [&](OutputTarget target, const std::string &reason, int status, Tick retryMs = 0) {
        asio::post(c.io, [&c, weak, target = std::move(target), reason, status, retryMs, flag = c.alive] {
            if (auto client = weak.lock(); client && *flag)
                c.gateway.reject(client, target, reason, status, retryMs);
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
    const bool proveRequired = state->fleet.recovery(FleetDefaults::from(*c.settings)).proveBeforeServing;
    const auto probeId = header(peer->headers, "x-anydrip-probe");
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
        pool = candidatesFor(*state, at, proveRequired);
    }
    if (pool.empty()) {
        bool active = false, proxy = false, paused = false, broken = false, proving = false;
        Tick soonest = 0;
        for (const auto &member : state->members) {
            if (!member.active() || member.standby || member.retiring)
                continue;
            active = true;
            if (!fleet.direct() && !fleet.perRequest() && member.proxy.empty())
                continue;
            proxy = true;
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
        return reject(target, "provider_unavailable", unavailable);
    }
    const auto cap = std::size_t(std::max(1, c.settings->integer("output.candidatesPerRequest")));
    const auto auth =
        anthropic ? OutputCandidate::Auth::ApiKey : OutputCandidate::Auth::Bearer;
    std::vector<std::string> leases;
    for (const auto *member : pool) {
        if (target.candidates.size() >= cap)
            break;
        const auto key = env(memberKeyEnv(fleet, member->index).c_str());
        if (key.empty())
            continue; // a member without its upstream key cannot serve
        OutputCandidate candidate;
        candidate.member = member->id;
        candidate.url = fleet.baseUrl + incoming.suffix;
        candidate.auth = auth;
        candidate.credential = key;
        candidate.identity = {{fleet.clientHeader, member->clientId}, {fleet.machineHeader, member->machineId}};
        candidate.userAgent = fleet.userAgent;
        candidate.proxy = member->proxy;
        if (!fleet.direct()) {
            const auto routes = c.reconciler->routes(member->id);
            if (routes.empty())
                continue;
            const auto route = selectRoute(c, fleet, routes);
            candidate.proxy = route;
            const auto lease = std::string(leasePrefix) + fleet.id + "." + std::to_string(state->revision) + "." +
                               target.requestId + "." + member->id;
            candidate.transportProxy = "http://" + lease + ":" + c.relaySecret + "@127.0.0.1:" +
                                       std::to_string(c.opt.admin);
            c.leases[lease] = {member->id, route, "",
                               now() + c.settings->integer("router.providerCallTimeoutSec") * msPerSecond};
            c.reconciler->used(member->id, route);
            leases.push_back(lease);
        }
        target.candidates.push_back(std::move(candidate));
    }
    if (target.candidates.empty()) {
        for (const auto &lease : leases)
            c.leases.erase(lease);
        return reject(target, fleet.direct() ? "provider_unavailable" : "proxy_unavailable", unavailable);
    }
    asio::post(c.io, [&c, weak, target = std::move(target), leases = std::move(leases), flag = c.alive] {
        if (!*flag)
            return;
        auto release = [&c, leases] {
            c.post([&c, leases] {
                for (const auto &lease : leases)
                    c.leases.erase(lease);
            });
        };
        const auto client = weak.lock();
        if (!client) {
            release();
            return;
        }
        const auto correlation = c.gateway.forward(
            client, target, [&c, leases, flag](const OutputOutcome &outcome) {
                if (*flag)
                    c.post([&c, leases, outcome] {
                        for (const auto &lease : leases)
                            c.leases.erase(lease);
                        c.reconciler->outcome(outcome.member, outcome);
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
    const auto user = basicUser(authorization, c.relaySecret);
    if (!user.starts_with(leasePrefix))
        return lease;
    const std::string_view body = std::string_view(user).substr(leasePrefix.size());
    const auto first = body.find('.');
    const auto second = first == std::string_view::npos ? first : body.find('.', first + 1);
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
        lower(authority) != upstreamAuthority(ref.fleet->fleet.baseUrl))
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
        const auto seconds = c.settings->integer("router.providerCallTimeoutSec");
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

void relayEvent(ControlContext &c, J event) {
    const auto kind = str(event, "event"), scope = str(event, "scope");
    if (kind == "tunnel_open" && !str(event, "request").empty())
        c.gateway.route(str(event, "request"), str(event, "proxy"));
    c.post([&c, event = std::move(event), kind, scope]() mutable {
        const auto proxy = str(event, "proxy"), error = str(event, "error");
        const auto member = scope.starts_with(memberScope) ? scope.substr(memberScope.size()) : "";
        // Only failures to reach or use the proxy itself; an idle tunnel closing proves nothing.
        static const std::set<std::string> definite = {"proxy_resolve_failed", "proxy_connect_failed",
                                                       "connect_timeout", "connect_failed"};
        if (kind == "route_failed" && definite.contains(error))
            c.reconciler->routeFailed(member, proxy);
        if (kind == "tunnel_open") {
            c.reconciler->routeReady(proxy);
            c.reconciler->used(member, proxy);
        }
        // Keep only the safe transport fields.
        J meta = {{"provider", member},
                  {"level", kind == "route_failed" || kind == "tunnel_rejected" ? "warn" : "info"}};
        if (const auto ref = c.reconciler->find(member))
            meta["fleet"] = ref.fleet->fleet.id;
        for (auto key : {"scope", "generation", "request", "proxy", "target", "setupMs", "error", "bytesUp",
                         "bytesDown", "warm", "trace", "stage"})
            if (event.contains(key))
                meta[key] = event[key];
        c.log("tunnel", kind, std::move(meta));
    });
}
} // namespace anydrip
