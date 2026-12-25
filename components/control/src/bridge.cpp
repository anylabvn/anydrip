#include "context.hpp"

// The bridge authenticates calls coming back from 9Router, picks the member's way out
// and hands the exchange to the output relay.
namespace anydrip {
namespace {
constexpr std::string_view bridgePrefix = "/bridge/", memberScope = "member-";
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
    std::string member, suffix; // suffix: API path below /v1
    bool versioned = false;
};

bool parsePath(const std::string &method, const std::string &url, Incoming &out) {
    const auto slash = url.find('/', bridgePrefix.size());
    if (slash == std::string::npos)
        return false;
    out.member = url.substr(bridgePrefix.size(), slash - bridgePrefix.size());
    out.suffix = url.substr(slash);
    out.versioned = out.suffix.starts_with("/v1/");
    if (out.versioned)
        out.suffix.erase(0, 3);
    static const std::set<std::string> posts = {"/chat/completions", "/responses", "/messages",
                                                "/messages/count_tokens", "/embeddings"};
    return !out.member.empty() && ((method == "GET" && out.suffix == "/models") ||
                                   (method == "POST" && posts.contains(out.suffix)));
}

std::string selectRoute(ControlContext &c, const MemberRef &ref, const std::vector<std::string> &routes) {
    const auto &fleet = ref.fleet->fleet;
    if (fleet.proxyMode == "round-robin")
        return routes[c.turns[fleet.id]++ % routes.size()];
    if (fleet.proxyMode == "random") {
        static std::mt19937 random(std::random_device{}());
        return routes[std::uniform_int_distribution<std::size_t>(0, routes.size() - 1)(random)];
    }
    return routes.front();
}

OutputTarget targetFor(const MemberRef &ref, const Incoming &incoming, const std::string &key) {
    const auto &fleet = ref.fleet->fleet;
    const auto &member = *ref.member;
    OutputTarget target;
    target.requestId = uid();
    target.fleet = fleet.id;
    target.provider = member.id;
    target.url = fleet.baseUrl + incoming.suffix;
    target.auth = fleet.kind == "anthropic-compatible" ? OutputTarget::Auth::ApiKey : OutputTarget::Auth::Bearer;
    target.credential = key;
    target.identity = {{fleet.clientHeader, member.clientId}, {fleet.machineHeader, member.machineId}};
    target.userAgent = fleet.userAgent;
    target.proxyRequired = !fleet.direct();
    target.inputModels = memberRefs(fleet, member);
    target.inputModels.push_back(fleet.combo);
    return target;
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
    const auto ref = c.reconciler->find(incoming.member);
    if (!ref) {
        reject({}, "unauthorized", forbidden);
        return;
    }
    const auto &fleet = ref.fleet->fleet;
    const auto &member = *ref.member;
    const auto key = env(memberKeyEnv(fleet, member.index).c_str());
    const bool anthropic = fleet.kind == "anthropic-compatible";
    const auto presented = header(peer->headers, anthropic ? "x-api-key" : "authorization");
    if (key.empty() || !sameSecret(presented, anthropic ? key : "Bearer " + key)) {
        reject({}, "unauthorized", forbidden);
        return;
    }
    auto target = targetFor(ref, incoming, key);
    if (!incoming.versioned && !anthropic) {
        reject(target, "route", routeMissing);
        return;
    }
    const bool models = incoming.suffix == "/models";
    if (!fleet.enabled && !models) {
        reject(target, "provider_disabled", unavailable);
        return;
    }
    const auto &health = member.health;
    const Tick at = epoch();
    if (!member.failure.empty() && c.reconciler->stopped(member.id)) {
        c.reconciler->blocked(member.id);
        reject(target, "provider_unavailable", unavailable);
        return;
    }
    if (health.circuit == "paused") {
        c.reconciler->blocked(member.id);
        reject(target, "provider_paused", unavailable);
        return;
    }
    if (health.circuit == "cooldown" && health.until > at) {
        c.reconciler->blocked(member.id);
        reject(target, "provider_cooldown", unavailable, health.until - at);
        return;
    }
    std::string leaseUser;
    if (!fleet.direct()) {
        const auto routes = c.reconciler->routes(member.id);
        if (routes.empty()) {
            c.reconciler->blocked(member.id);
            reject(target, "proxy_unavailable", unavailable);
            return;
        }
        target.proxy = selectRoute(c, ref, routes);
        leaseUser = std::string(memberScope) + member.id + "." + std::to_string(ref.fleet->revision) + "." +
                    target.requestId;
        target.transportProxy = "http://" + leaseUser + ":" + c.relaySecret + "@127.0.0.1:" +
                                std::to_string(c.opt.admin);
        c.leases[leaseUser] = {member.id, target.proxy, "",
                               now() + c.settings->integer("router.providerCallTimeoutSec") * msPerSecond};
        c.reconciler->used(member.id, target.proxy);
    }
    asio::post(c.io, [&c, weak, target = std::move(target), leaseUser, flag = c.alive] {
        if (!*flag)
            return;
        auto release = [&c, leaseUser] { c.post([&c, leaseUser] { c.leases.erase(leaseUser); }); };
        const auto client = weak.lock();
        if (!client) {
            release();
            return;
        }
        const auto correlation = c.gateway.forward(
            client, target, [&c, leaseUser, member = target.provider, flag](const OutputOutcome &outcome) {
                if (*flag)
                    c.post([&c, leaseUser, member, outcome] {
                        c.leases.erase(leaseUser);
                        c.reconciler->outcome(member, outcome);
                    });
            });
        // Queued before any CONNECT for this exchange can be resolved (single control thread).
        if (!leaseUser.empty())
            c.post([&c, leaseUser, trace = correlation.trace] {
                if (const auto lease = c.leases.find(leaseUser); lease != c.leases.end())
                    lease->second.trace = trace;
            });
    });
}

RouteLease leaseFor(ControlContext &c, const std::string &authorization, const std::string &authority) {
    RouteLease lease;
    lease.denied = "unauthorized";
    const auto user = basicUser(authorization, c.relaySecret);
    const auto first = user.find('.'), second = first == std::string::npos ? first : user.find('.', first + 1);
    if (!user.starts_with(memberScope) || second == std::string::npos)
        return lease;
    const auto id = user.substr(memberScope.size(), first - memberScope.size());
    const auto revision = user.substr(first + 1, second - first - 1);
    const auto ref = c.reconciler->find(id);
    if (!ref || std::to_string(ref.fleet->revision) != revision ||
        lower(authority) != upstreamAuthority(ref.fleet->fleet.baseUrl))
        return lease;
    const auto &fleet = ref.fleet->fleet;
    lease.routes = c.reconciler->routes(id);
    if (lease.routes.empty()) {
        lease.denied = "proxy_unavailable";
        return lease;
    }
    const auto active = c.leases.find(user);
    lease.denied.clear();
    lease.scope = std::string(memberScope) + id;
    lease.generation = revision;
    lease.preferred = active != c.leases.end() ? active->second.preferred : ref.member->proxy;
    if (const auto found = std::find(lease.routes.begin(), lease.routes.end(), lease.preferred);
        found != lease.routes.end())
        std::rotate(lease.routes.begin(), found, found + 1);
    else
        lease.preferred = lease.routes.front();
    if (active != c.leases.end()) {
        lease.request = user.substr(second + 1);
        lease.trace = active->second.trace;
    }
    lease.exclusive = fleet.exclusive();
    lease.rotate = fleet.perRequest();
    lease.fleet = fleet.id;
    lease.provider = id;
    return lease;
}
} // namespace

void serveBridge(ControlContext &c, Peer client) {
    Incoming incoming;
    if (!parsePath(client->method, client->url, incoming)) {
        c.gateway.reject(client, {}, "route", routeMissing);
        return;
    }
    client->expire(c.ioSettings->integer("router.providerCallTimeoutSec"));
    c.post([&c, weak = std::weak_ptr<Client>(client), incoming] { admit(c, weak, incoming); });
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
