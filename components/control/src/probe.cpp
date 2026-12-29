#include "context.hpp"
#include "anydrip/gateway/opencode.hpp"
#include "anydrip/network/opencode_tls.hpp"
#include "anydrip/network/transport.hpp"

// Calls our own bridge exactly as 9Router would, so the fleet provider is proven over its real
// path. The reply is only drained: the reconciler learns the result from the outcome. A built-in
// provider (opencode) is probed directly with its own transport through the member's proxy: the
// relay is transparent and never shapes a request for it.
namespace anydrip {
namespace {
constexpr std::size_t drainBytes = 4096;

struct Probe : std::enable_shared_from_this<Probe> {
    asio::ip::tcp::socket socket;
    asio::steady_timer deadline;
    std::string request;
    std::array<char, drainBytes> reply{};

    Probe(asio::io_context &io, std::string text) : socket(io), deadline(io), request(std::move(text)) {}

    void start(int port, int timeoutSec) {
        auto self = shared_from_this();
        deadline.expires_after(std::chrono::seconds(timeoutSec));
        deadline.async_wait([self](auto error) {
            if (!error)
                self->close();
        });
        socket.async_connect({asio::ip::address_v4::loopback(), static_cast<unsigned short>(port)},
                             [self](auto error) {
                                 if (error)
                                     return self->close();
                                 asio::async_write(self->socket, asio::buffer(self->request),
                                                   [self](auto failed, std::size_t) {
                                                       failed ? self->close() : self->drain();
                                                   });
                             });
    }
    void drain() {
        socket.async_read_some(asio::buffer(reply), [self = shared_from_this()](auto error, std::size_t) {
            error ? self->close() : self->drain();
        });
    }
    void close() {
        asio::error_code ignored;
        socket.close(ignored);
        deadline.cancel();
    }
};

void probeOpencode(ControlContext &c, const std::string &fleetId, const std::string &memberId,
                   const std::string &model) {
    const auto *state = c.reconciler->fleet(fleetId);
    const auto ref = c.reconciler->find(memberId);
    auto fail = [&](const std::string &error, const std::string &proxy) {
        OutputOutcome outcome;
        outcome.fleet = fleetId;
        outcome.member = memberId;
        outcome.proxy = proxy;
        outcome.status = 503;
        outcome.error = error;
        outcome.probe = true;
        c.post([&c, memberId, outcome, flag = c.alive]() {
            if (*flag)
                c.reconciler->outcome(memberId, outcome);
        });
    };
    if (!state || !ref)
        return fail("provider_unavailable", {});
    const auto &fleet = state->fleet;
    std::string proxy = ref.member->proxy;
    const auto &routes = c.reconciler->routes(memberId);
    if (proxy.empty() || (!routes.empty() && std::find(routes.begin(), routes.end(), proxy) == routes.end()))
        proxy = routes.empty() ? std::string() : routes.front();
    if (!fleet.direct() && proxy.empty())
        return fail("proxy_unavailable", proxy);
    const auto url = opencodeBaseUrl(fleet.baseUrl) + "/chat/completions";
    const J messages = J::array({{{"role", "user"}, {"content", "ping"}}});
    const J body = J{{"model", model}, {"max_tokens", 8}, {"stream", false}, {"messages", messages}};
    const auto raw = dump(body);
    const auto userAgent = opencodeUserAgent(fleet.userAgent);
    const int timeout = std::max(1, c.settings->integer("fleet.probeTimeoutSec")) * 1000;
    asio::post(c.probes, [&c, fleetId, memberId, proxy, url, raw, userAgent, timeout, flag = c.alive]() mutable {
        if (!*flag)
            return;
        const auto payload = opencodeBody(raw);
        const Tick started = now();
        Result result = opencodeProbe(userAgent, [&](const Headers &headers) {
            return opencodeFetch(url, timeout, proxy, "POST", payload, headers);
        });
        const Tick ms = now() - started;
        OutputOutcome outcome;
        outcome.fleet = fleetId;
        outcome.member = memberId;
        outcome.proxy = proxy;
        outcome.status = int(result.status);
        outcome.ms = ms;
        outcome.ttfbMs = ms;
        outcome.established = true;
        outcome.error = result.error;
        outcome.probe = true;
        outcome.retryAfterMs = result.retryAfterMs;
        outcome.proxyFailure = result.status == 407 ||
                               (result.status == 0 &&
                                (result.error == "proxy" || result.error == "connect" || result.error == "dns"));
        c.post([&c, memberId, outcome, flag]() {
            if (*flag)
                c.reconciler->outcome(memberId, outcome);
        });
    });
}
} // namespace

void probeMember(ControlContext &c, std::string fleetId, std::string memberId, std::string header,
                 std::string kind, std::string model) {
    if (const auto *state = c.reconciler->fleet(fleetId);
        state && opencodeFree(state->fleet.baseUrl, state->fleet.noAuth())) {
        probeOpencode(c, fleetId, memberId, model);
        return;
    }
    // The relay's own probe timeout fires first; this deadline is only the safety net.
    const int timeout = std::max(1, c.settings->integer("fleet.probeTimeoutSec")) + 5;
    const bool anthropic = kind == "anthropic-compatible";
    const J messages = J::array({{{"role", "user"}, {"content", "ping"}}});
    const J body = anthropic ? J{{"model", model}, {"max_tokens", 8}, {"messages", messages}}
                             : J{{"model", model}, {"max_tokens", 8}, {"stream", false}, {"messages", messages}};
    const auto payload = dump(body);
    auto text = "POST /bridge/" + fleetId + (anthropic ? "/v1/messages" : "/v1/chat/completions") +
                " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(c.opt.admin) + "\r\n" + header +
                "\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(payload.size()) +
                "\r\n" + (memberId.empty() ? std::string() : "X-AnyDrip-Probe: " + memberId + "\r\n") +
                "Connection: close\r\n\r\n" + payload;
    asio::post(c.io, [&c, text = std::move(text), timeout, flag = c.alive]() mutable {
        if (*flag)
            std::make_shared<Probe>(c.io, std::move(text))->start(c.opt.admin, timeout);
    });
}
} // namespace anydrip
