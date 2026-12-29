#include "anydrip/core/metrics.hpp"
#include "anydrip/core/settings.hpp"
#include "anydrip/gateway/gateway.hpp"
#include "anydrip/gateway/guard.hpp"
#include "anydrip/gateway/limits.hpp"
#include "anydrip/gateway/opencode.hpp"
#include "anydrip/network/opencode_tls.hpp"
#include "anydrip/network/transport.hpp"
#include "anydrip/network/proxy_relay.hpp"
#include "anydrip/network/tunnel_config.hpp"
#include "anydrip/proxy/endpoint.hpp"
#include "../../components/gateway/src/exchange.hpp"
#include <asio.hpp>
#include <asio/ssl.hpp>
#include <curl/curl.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <iostream>
#include <sstream>
#include <thread>

namespace {
using namespace anydrip;

std::shared_ptr<const Settings> settingsWith(const J &patch = J::object()) {
    return std::make_shared<const Settings>(Settings::defaults().with(patch));
}

bool accepted(const J &patch) {
    try {
        Settings::defaults().with(patch);
        return true;
    } catch (const std::invalid_argument &) {
        return false;
    }
}

GatewayEndpoint deadEndpoint() { return {"http://127.0.0.1:1", "", 64}; }

// Runs the loop until the predicate holds; fails instead of hanging.
void runUntil(asio::io_context &io, const std::function<bool()> &done, const std::string &what, int ms = 5000) {
    const auto deadline = now() + ms;
    io.restart();
    while (!done()) {
        require(now() < deadline, "Timed out: " + what);
        io.run_one_for(std::chrono::milliseconds(5));
    }
}

Peer detached(asio::io_context &io) { return std::make_shared<Client>(tcp::socket(io)); }

// A real loopback HTTP exchange: the client end of one request against a listener in the same loop.
struct Caller {
    tcp::socket socket;
    std::string request, reply;
    std::array<char, 4096> buffer{};
    bool closed = false;
    Caller(asio::io_context &io, int port, const std::string &method, const std::string &path,
           const std::string &body, const std::string &headers = "")
        : socket(io), request(method + " " + path + " HTTP/1.1\r\nHost: loopback\r\n" + headers +
                              "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) +
                              "\r\n\r\n" + body) {
        socket.connect({asio::ip::make_address("127.0.0.1"), static_cast<unsigned short>(port)});
        asio::async_write(socket, asio::buffer(request), [](auto, auto) {});
        read();
    }
    void read() {
        socket.async_read_some(asio::buffer(buffer), [this](auto ec, std::size_t n) {
            reply.append(buffer.data(), n);
            if (ec)
                closed = true;
            else
                read();
        });
    }
};

struct Upstream {
    Server server;
    std::vector<Headers> seen;
    std::vector<int> statuses; // consumed per request, then 200
    static constexpr const char *good =
        R"({"choices":[{"message":{"content":"ok"},"finish_reason":"stop"}]})";
    explicit Upstream(asio::io_context &io)
        : server(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()), [this](Peer c) {
              seen.push_back(c->headers);
              int status = 200;
              if (!statuses.empty()) {
                  status = statuses.front();
                  statuses.erase(statuses.begin());
              }
              c->reply(status, status == 200 ? good : R"({"error":"busy"})", "application/json",
                       status == 429 ? "Retry-After: 7\r\n" : "");
          }) {}
    int port() { return server.acceptor.local_endpoint().port(); }
    std::string url() { return "http://127.0.0.1:" + std::to_string(port()); }
};

std::vector<J> named(const std::vector<J> &spans, const std::string &hopName, const std::string &name) {
    std::vector<J> result;
    for (const auto &span : spans)
        if (span["hop"] == hopName && span["name"] == name)
            result.push_back(span);
    return result;
}

void inspection() {
    DurationHistogram duration;
    const auto empty = duration.json();
    require(empty["count"] == 0 && empty["approximate"] == true);
    for (const auto *key : {"avgMs", "minMs", "maxMs", "p50Ms", "p95Ms", "p99Ms"})
        require(empty[key].is_null(), "Empty duration must not invent a zero sample");
    duration.record(0);
    require(duration.json()["p99Ms"] == 0 && duration.json()["minMs"] == 0);
    duration.record(6);
    duration.record(10);
    const auto measured = duration.json();
    require(measured["count"] == 3 && measured["minMs"] == 0 && measured["maxMs"] == 10);
    require(measured["p50Ms"] == 7 && measured["p95Ms"] == 10 && measured["p99Ms"] == 10,
            "Duration quantiles must use inclusive bucket upper bounds");
    DurationHistogram longDuration;
    longDuration.record(86400001);
    require(longDuration.json()["p99Ms"] == 86400001, "Terminal duration bucket must remain an observed upper bound");
    DurationHistogram negative;
    negative.record(-1);
    require(negative.json()["count"] == 1 && negative.json()["avgMs"] == 0 && negative.json()["minMs"] == 0 &&
                negative.json()["p99Ms"] == 0,
            "Negative elapsed time must clamp without dropping a completed sample");

    require(endpoint("1.1.1.1:00080") == "http://1.1.1.1:80");
    require(endpoint("127.0.0.1:1080").empty());
    require(endpoint("http://a:b@1.1.1.1:88").empty());
    require(retryAfter("10") == 10000);
    require(retryable("http_503") && !retryable("http_401"));
    // The ceiling is the schema's own maximum for the wait it configures, not a number in the code.
    const auto wait = std::find_if(Settings::schema()["settings"].begin(), Settings::schema()["settings"].end(),
                                   [](const J &spec) { return str(spec, "key") == "fleet.rateLimitWaitSec"; });
    require(wait != Settings::schema()["settings"].end(), "The wait ceiling comes from the schema");
    const auto ceiling = Tick((*wait)["max"].get<int>()) * 1000;
    require(retryAfter("999999999") == ceiling, "Retry-After is clamped to the longest configured wait");
    require(retryAfter("999999999999999999999") == ceiling, "An out-of-range Retry-After is the same clamp");
    require(retryAfter("30") == 30000, "A wait inside the ceiling is honoured exactly");

    // A body nested deeper than the parse limit is refused, never stacked: the reviewer's 12,000 levels
    // used to overflow the stack before any caller could answer.
    const std::string deep = R"({"error":)" + std::string(std::size_t(parseDepthLimit()) + 1, '[') +
                             std::string(std::size_t(parseDepthLimit()) + 1, ']') + "}";
    require(parseBody(deep).is_discarded(), "A too-deep body is refused");
    require(validateJson(deep, "/v1/chat/completions") == "invalid_json", "A too-deep body is invalid_json");
    require(appError(parseBody(deep)).empty(), "A refused body is not classified");
    Events deepStream(4096);
    deepStream.feed("data: " + deep + "\n\n");
    require(deepStream.error == "invalid_sse", "A too-deep event is invalid_sse");
    require(!parseBody(R"({"a":[[[["ok"]]]]})").is_discarded(), "Ordinary nesting still parses");
    require(parseBody(R"({"a":"]"})").is_object(), "A bracket inside a string is not nesting");
    require(validateJson(R"({"error":{"type":"authentication_error"}})", "") == "auth");
    require(validateJson(
                R"({"choices":[{"message":{"tool_calls":[{"function":{"name":"go","arguments":"{"}}]},"finish_reason":"tool_calls"}]})",
                "/v1/chat/completions") == "tool_incomplete");
    Events s(1024);
    const std::string stream =
        ":test\r\ndata: {\"choices\":[{\"delta\":{\"content\":\"hello\"}}]}\r\n\r\ndata: [DONE]\n\n";
    for (const char c : stream)
        s.feed(std::string_view(&c, 1));
    require(s.finish(true).empty() && s.meaningful);
    Events truncated(1024);
    truncated.feed("data: {}\n\ndata: [DONE]");
    require(truncated.finish(true) == "truncated");
    Events bounded(16);
    bounded.feed("data: {\"a\":\"0123456789012345\"}\n\n");
    require(bounded.error == "event_too_large", "Event size follows the configured ceiling");

    Window w;
    w.hits.push_back(500);
    const RateLimits perSecond{0, 1};
    require(!w.allows(perSecond, 1499) && w.allows(perSecond, 1500));
    require(w.availableAt(perSecond, 1000) == 1500, "The next start time is computable without polling");
    w.active = 1;
    require(w.availableAt({1}, 2000) == Window::never, "A full concurrency slot waits for a completion");

    // The fast top-level model reader must agree with the full parser on every shape.
    const std::string nested = std::string(std::size_t(parseDepthLimit()) + 1, '[') +
                               std::string(std::size_t(parseDepthLimit()) + 1, ']');
    for (const auto &body : {std::string(R"({"model":"oc/lab","messages":[]})"),
                             std::string(R"({"messages":[{"role":"user","content":"{\"model\":\"fake\"}"}],"model":"oc/lab"})"),
                             std::string(R"({"model":"oc/lab","nested":{"model":"inner"},"list":[1,2,{"model":"x"}]})"),
                             std::string(R"({"model":"first","model":"last"})"),
                             std::string(R"({"model":"oc/lab"} )"),
                             std::string(R"({"model":123})"),
                             std::string(R"({"model":null})"),
                             std::string(R"({"model":"oc\/lab"})"),
                             std::string(R"({"mod\u0065l":"oc/lab"})"),
                             std::string(R"({"model":"oc/lab",})"),
                             std::string(R"({"model":"oc/lab"} trailing)"),
                             std::string(R"({"messages":[]})"),
                             std::string(R"({})"),
                             std::string(R"([])"),
                             std::string(R"("model")"),
                             std::string(R"({"model":"oc/lab","deep":)" + nested + "}"),
                             std::string(R"({"deep":)" + nested + R"(,"model":"oc/lab"})")})
        require(requestModel(body) == str(parseBody(body), "model"),
                "requestModel disagrees with the full parser: " + body);
    require(requestModel(R"({"model":"oc/lab","messages":[]})") == "oc/lab");

    const Headers mixed = {{"Content-Type", "application/json"}, {"Connection", "keep-alive, X-Custom"}};
    require(header(mixed, "content-type") == "application/json" && header(mixed, "missing").empty(),
            "Header lookup is case-insensitive without lowercasing every name");
    const auto hopHeaders = hop(mixed);
    require(hopHeaders.contains("keep-alive") && hopHeaders.contains("x-custom") && hopHeaders.contains("host") &&
                !hopHeaders.contains("content-type"),
            "Hop headers follow Connection tokens without building a set");
}

void settingsBounds() {
    require(!accepted({{"input.maxActive", -1}}));
    for (const auto *url : {"http://127.0.0.1:18080", "socks5://trusted.example:1080", ""})
        require(accepted({{"router.viaProxy", url}}), "Safe router proxy rejected");
    for (const auto *url : {"http://user:pass@proxy:80", "http://proxy:80/", "http://proxy:80?x", "http://proxy:0",
                            "socks5h://proxy:1080", "http://proxy", "http://proxy:80\n"})
        require(!accepted({{"router.viaProxy", url}}), "Unsafe router proxy accepted");

    const J boundary = {{"output.standbyMode", "fixed"}, {"output.connectMs", 50}, {"output.setupBudgetMs", 100},
                        {"output.parallelAttempts", 4}, {"output.standbyMin", 0}, {"output.standbyMax", 8},
                        {"output.standbyTtlMs", 100}, {"output.standbyIdleSec", 1}, {"output.standbyTotal", 0},
                        {"output.proxyPauseMs", 100}, {"output.maxActive", 1}, {"output.maxAttempts", 1},
                        {"output.backupDelayMs", 0}};
    const auto limits = TunnelConfig::from(*settingsWith(boundary));
    require(!limits.adaptive && limits.connectMs == 50 && limits.budgetMs == 100 && limits.parallel == 4 &&
                limits.standbyMin == 0 && limits.standbyMax == 8 && limits.standbyTtlMs == 100 &&
                limits.standbyIdleSec == 1 && limits.standbyTotal == 0 && limits.pauseMs == 100 &&
                limits.maxActive == 1 && limits.maxAttempts == 1 && limits.backupDelayMs == 0,
            "Tunnel configuration must carry the settings unchanged");
    require(accepted({{"output.maxActive", 1024}, {"output.maxAttempts", 100}, {"output.backupDelayMs", 10000}}));
    for (const auto &invalid : {J{{"output.standbyMode", "unknown"}}, J{{"output.connectMs", 49}},
                                J{{"output.setupBudgetMs", 99}}, J{{"output.parallelAttempts", 5}},
                                J{{"output.standbyMin", -1}}, J{{"output.standbyMax", 9}},
                                J{{"output.standbyTtlMs", 99}}, J{{"output.standbyIdleSec", 0}},
                                J{{"output.standbyTotal", 129}}, J{{"output.proxyPauseMs", 99}},
                                J{{"output.maxActive", 0}}, J{{"output.maxActive", 1025}},
                                J{{"output.maxAttempts", 0}}, J{{"output.maxAttempts", 101}},
                                J{{"output.backupDelayMs", -1}}, J{{"output.backupDelayMs", 10001}},
                                J{{"output.maxActive", 1.5}}, J{{"output.maxAttempts", true}},
                                J{{"output.backupDelayMs", "60"}},
                                J{{"output.standbyMin", 4}, {"output.standbyMax", 3}}})
        require(!accepted(invalid), "Invalid tunnel setting accepted: " + invalid.dump());
}

void queuedCancellation() {
    asio::io_context io;
    Gateway gateway(io, deadEndpoint(), settingsWith(), {});
    const auto initial = gateway.stats();
    require(initial["input"]["latency"].is_null() && initial["router"]["latency"].is_null() &&
            initial["output"]["http"]["latency"].is_null());
    require(initial["input"]["ttfb"].is_null() && initial["input"]["queueWait"].is_null() &&
            initial["input"]["deadtime"].is_null() && initial["router"]["ttfb"].is_null() &&
            initial["router"]["deadtime"].is_null() && initial["output"]["http"]["ttfb"].is_null() &&
            initial["output"]["http"]["deadtime"].is_null() && initial["output"]["http"]["failover"].is_null(),
            "Unused diagnostic histograms must not invent samples");
    require(initial["input"]["peakActive"] == 0 && initial["input"]["peakQueued"] == 0 &&
            initial["router"]["totals"]["breakerTrips"] == 0 &&
            initial["output"]["http"]["totals"]["failovers"] == 0 &&
            initial["output"]["http"]["totals"]["switches"] == 0);
    require(initial["input"]["reservedBytes"] == 0 && initial["input"]["oldestQueuedMs"] == 0 &&
            initial["startedAt"].get<Tick>() > 0 && initial["uptimeMs"].get<Tick>() >= 0);

    auto rejected = detached(io);
    rejected->closed = true;
    OutputTarget target;
    target.provider = "member-1";
    gateway.reject(rejected, target, "provider_unavailable");
    auto stats = gateway.stats();
    const auto &http = stats["output"]["http"];
    require(http["totals"]["rejected"] == 1 && http["totals"]["attempts"] == 0 &&
            stats["input"]["totals"]["received"] == 0 && stats["input"]["totals"]["failed"] == 0);
    require(http["latency"]["count"] == 1 && http["rejections"][0]["code"] == "provider_unavailable" &&
            stats["router"]["latency"].is_null());

    auto queued = detached(io);
    queued->url = "/v1/models";
    queued->method = "GET";
    gateway.pause();
    gateway.submit(queued);
    const auto pending = gateway.stats();
    require(pending["input"]["queued"] == 1 && pending["input"]["active"] == 0 &&
            pending["input"]["reservedBytes"] == Settings::defaults().integer("input.responseBufferKiB") * 1024 &&
            pending["input"]["latency"].is_null() && pending["input"]["peakQueued"] == 1);
    require(gateway.cancel(pending["input"]["requests"][0]["id"].get<std::string>()));
    runUntil(io, [&] { return gateway.stats()["input"]["queued"] == 0; }, "queued cancellation");
    stats = gateway.stats();
    const auto &totals = stats["input"]["totals"];
    require(totals["received"] == 1 && totals["accepted"] == 1 && totals["cancelled"] == 1 && totals["failed"] == 1);
    require(stats["router"]["totals"]["attempts"] == 0 && stats["input"]["latency"]["count"] == 1 &&
                stats["router"]["latency"].is_null() && stats["input"]["reservedBytes"] == 0 &&
                stats["input"]["oldestQueuedMs"] == 0,
            "Queued cancellation must release its reservation and record only ingress duration");
    require(stats["input"]["deadtime"]["count"] == 1 && stats["input"]["queueWait"].is_null() &&
                stats["input"]["ttfb"].is_null(),
            "A request cancelled before its first send has deadtime but no queue wait or first byte");
}

OutputTarget unitTarget(const std::string &url) {
    OutputTarget target;
    target.fleet = "fleet-unit";
    target.provider = "fleet-unit";
    target.proxyRequired = false;
    OutputCandidate candidate;
    candidate.member = "member-unit";
    candidate.url = url;
    candidate.credential = "unit-key";
    target.candidates.push_back(std::move(candidate));
    return target;
}

void preadmission() {
    asio::io_context io;
    Gateway gateway(io, deadEndpoint(), settingsWith(), {});
    int completions = 0;
    OutputOutcome outcome;
    const auto record = [&](const OutputOutcome &result) {
        ++completions;
        outcome = result;
    };
    auto closed = detached(io);
    closed->closed = true;
    auto target = unitTarget("http://127.0.0.1:1/models");
    target.candidates[0].transportProxy = "http://lease:secret@127.0.0.1:1";
    gateway.forward(closed, target, record);
    require(completions == 1 && outcome.cancelled && outcome.status == 499 && outcome.shielded &&
            !outcome.established && !outcome.proxyFailure);
    target.candidates[0].credential = "bad key";
    gateway.forward(detached(io), target, record);
    require(completions == 2 && outcome.status == 503 && outcome.error == "provider_unavailable" &&
            outcome.shielded && !outcome.established && !outcome.proxyFailure && !outcome.committed);
    target = unitTarget("http://127.0.0.1:1/models");
    target.proxyRequired = true;
    gateway.forward(detached(io), target, record);
    require(completions == 3 && outcome.error == "proxy_unavailable" && outcome.attempts == 0,
            "A fleet that requires a proxy must never fall back to a direct call");
    require(gateway.stats()["output"]["http"]["totals"]["attempts"] == 0,
            "Preadmission completion must not count a transport attempt");
}

void boundedAdmission() {
    asio::io_context io;
    const J small = {{"input.queueSize", 1}, {"input.memoryMiB", 1}, {"input.responseBufferKiB", 512}};
    Gateway gateway(io, deadEndpoint(), settingsWith(small), {});
    gateway.pause();
    auto submit = [&](std::size_t bytes) {
        auto peer = detached(io);
        peer->method = "POST";
        peer->url = "/v1/chat/completions";
        peer->body.assign(bytes, 'x');
        gateway.submit(peer);
    };
    auto rejections = [&](const std::string &code) {
        const J rows = gateway.stats()["input"]["rejections"];
        for (const auto &row : rows)
            if (row["code"] == code)
                return row["count"].get<int>();
        return 0;
    };
    submit(0);
    submit(0);
    auto input = gateway.stats()["input"];
    require(input["totals"]["accepted"] == 1 && input["totals"]["rejected"] == 1 && rejections("queue_full") == 1 &&
                input["reservedBytes"] == 512 * 1024 && input["limits"]["memoryBytes"] == 1048576,
            "Queue rejection must not reserve a second response buffer");
    J wider = small;
    wider["input.queueSize"] = 2;
    gateway.configure(settingsWith(wider));
    submit(1);
    input = gateway.stats()["input"];
    require(rejections("memory_full") == 1 && input["queued"] == 1 && input["reservedBytes"] == 512 * 1024,
            "Memory rejection must preserve existing reservations");
    gateway.resume(true);
    submit(0);
    const auto stats = gateway.stats();
    require(rejections("draining") == 1 && stats["input"]["latency"]["count"] == 3 &&
                stats["router"]["latency"].is_null() && stats["input"]["totals"]["accepted"] == 1,
            "Rejected admissions must be counted once without fabricating router attempts");
}

void reservationModes() {
    asio::io_context io;
    const J base = {{"input.queueSize", 4}, {"input.memoryMiB", 1}, {"input.responseBufferKiB", 512},
                    {"input.initialBufferKiB", 64}};
    auto submit = [&](Gateway &gateway, std::size_t bytes) {
        auto peer = detached(io);
        peer->method = "POST";
        peer->url = "/v1/chat/completions";
        peer->body.assign(bytes, 'x');
        gateway.submit(peer);
    };
    {
        Gateway gateway(io, deadEndpoint(), settingsWith(base), {});
        gateway.pause();
        submit(gateway, 0);
        require(gateway.stats()["input"]["reservedBytes"] == 512 * 1024, "adaptive reserves the response cap");
    }
    {
        J passthrough = base;
        passthrough["input.streamMode"] = "passthrough";
        Gateway gateway(io, deadEndpoint(), settingsWith(passthrough), {});
        gateway.pause();
        submit(gateway, 10);
        require(gateway.stats()["input"]["reservedBytes"] == 10, "passthrough reserves only the request body");
    }
    {
        J initial = base;
        initial["input.streamMode"] = "initial";
        Gateway gateway(io, deadEndpoint(), settingsWith(initial), {});
        gateway.pause();
        submit(gateway, 0);
        require(gateway.stats()["input"]["reservedBytes"] == 64 * 1024 + CURL_MAX_WRITE_SIZE,
                "initial reserves only the first buffer plus one chunk");
    }
}

// Sends an SSE head and one meaningful event, then waits for release() before finishing.
struct StreamingUpstream {
    tcp::acceptor acceptor;
    std::shared_ptr<tcp::socket> conn;
    std::string request;
    std::array<char, 4096> buf{};
    bool release = false, written = false, tailSent = false;
    explicit StreamingUpstream(asio::io_context &io) : acceptor(io, {tcp::v4(), 0}) { accept(); }
    int port() const { return acceptor.local_endpoint().port(); }
    std::string url() { return "http://127.0.0.1:" + std::to_string(port()); }
    void accept() {
        acceptor.async_accept([this](auto ec, tcp::socket socket) {
            if (ec)
                return;
            conn = std::make_shared<tcp::socket>(std::move(socket));
            read();
        });
    }
    void read() {
        conn->async_read_some(asio::buffer(buf), [this](auto ec, std::size_t n) {
            if (ec)
                return;
            request.append(buf.data(), n);
            if (request.find("\r\n\r\n") == std::string::npos)
                return read();
            static const std::string first =
                "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\n\r\n" +
                chunked("data: {\"choices\":[{\"delta\":{\"content\":\"ok\"}}]}\n\n");
            auto out = std::make_shared<std::string>(first);
            asio::async_write(*conn, asio::buffer(*out), [this, out](auto, auto) {
                written = true;
                sendTail();
            });
        });
    }
    static std::string chunked(const std::string &s) {
        char size[24];
        const auto end = std::to_chars(size, size + sizeof(size), s.size(), 16).ptr;
        return std::string(size, end) + "\r\n" + s + "\r\n";
    }
    void sendTail() {
        if (tailSent || !written || !release)
            return;
        tailSent = true;
        auto out = std::make_shared<std::string>(chunked("data: [DONE]\n\n") + "0\r\n\r\n");
        asio::async_write(*conn, asio::buffer(*out), [this, out](auto, auto) {});
    }
    void finish() {
        release = true;
        sendTail();
    }
};

void reservationReleasedAtCommit() {
    asio::io_context io;
    StreamingUpstream upstream(io);
    const J settings = {{"input.responseBufferKiB", 512}, {"input.initialBufferKiB", 64},
                         {"input.memoryMiB", 1}, {"input.queueSize", 4}};
    Gateway gateway(io, {upstream.url(), "", 64}, settingsWith(settings), {});
    Server front(io, "127.0.0.1", 0, 8, HttpLimits::from(Settings::defaults()),
                 [&](Peer c) { gateway.submit(c); });
    Caller caller(io, front.acceptor.local_endpoint().port(), "POST", "/v1/chat/completions",
                  R"({"model":"oc/lab","messages":[]})");
    runUntil(io, [&] {
        const auto stats = gateway.stats()["input"];
        return stats["active"] == 1 && stats["reservedBytes"] < 512 * 1024;
    }, "commit releases the unused reservation");
    const auto reserved = gateway.stats()["input"]["reservedBytes"].get<Tick>();
    require(reserved > 0 && reserved < 512 * 1024, "only the held buffer stays charged after commit");
    upstream.finish();
    runUntil(io, [&] { return caller.closed; }, "stream completes");
    require(caller.reply.find(" 200 ") != std::string::npos && caller.reply.find("data: [DONE]") != std::string::npos,
            "the stream reaches the client");
    require(gateway.stats()["input"]["reservedBytes"] == 0, "finish returns the rest of the reservation");
}

void connectionSlotReleasedOnClose() {
    asio::io_context io;
    Server front(io, "127.0.0.1", 0, 1, HttpLimits::from(Settings::defaults()),
                 [](Peer c) { c->reply(200, R"({"ok":true})"); });
    const int port = front.acceptor.local_endpoint().port();
    Caller first(io, port, "GET", "/v1/models", "");
    runUntil(io, [&] { return first.closed; }, "first response");
    require(first.reply.find(" 200 ") != std::string::npos, "first request served");
    // The peer closes after reading the answer; the single slot must be free right away, not after
    // the linger timer.
    asio::error_code ignored;
    first.socket.close(ignored);
    io.restart();
    io.poll();
    Caller second(io, port, "GET", "/v1/models", "");
    runUntil(io, [&] { return second.closed; }, "second response on the freed slot", 1000);
    require(second.reply.find(" 200 ") != std::string::npos, "the connection slot is released when the peer closes");
}

void runningDestruction() {
    asio::io_context io;
    OutputOutcome outcome;
    int completions = 0;
    {
        Gateway gateway(io, deadEndpoint(), settingsWith(), {});
        auto peer = detached(io);
        peer->method = "GET";
        gateway.forward(peer, unitTarget("http://127.0.0.1:1/models"), [&](const OutputOutcome &result) {
            ++completions;
            outcome = result;
        });
        const auto stats = gateway.stats();
        require(stats["output"]["http"]["totals"]["attempts"] == 1 && stats["output"]["http"]["active"] == 1);
        require(stats["input"]["totals"]["received"] == 0 && stats["input"]["rate"]["rpm"] == 0);
    }
    require(completions == 1 && outcome.provider == "fleet-unit" && outcome.member == "member-unit" &&
            outcome.fleet == "fleet-unit" && outcome.cancelled && outcome.error == "cancelled" &&
            !outcome.proxyFailure && outcome.status == 499 && !outcome.shielded && !outcome.established);
}

// Whole chain on loopback: admission, live reconfiguration, one retry, trace spans and series.
void loopbackChain() {
    asio::io_context io;
    Upstream router(io), provider(io);
    std::vector<J> spans, events;
    const J base = {{"input.minGapMs", 0}, {"router.retryDelayMs", 1}, {"system.seriesStepSec", 1},
                    {"system.seriesPoints", 10}};
    Gateway gateway(io, {router.url(), "", 64}, settingsWith(base),
                    {[&](J e) { events.push_back(std::move(e)); }, [&](J s) { spans.push_back(std::move(s)); }});
    gateway.setUsableProbe([] { return 3; });
    Server front(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()),
                 [&](Peer c) { gateway.submit(c); });
    const int port = front.acceptor.local_endpoint().port();
    const std::string body = R"({"model":"combo-a","messages":[]})";

    router.statuses = {503};
    Caller first(io, port, "POST", "/v1/chat/completions", body);
    runUntil(io, [&] { return first.closed; }, "retried request");
    require(first.reply.find(" 200 ") != std::string::npos && router.seen.size() == 2, "One retry after 503");
    const auto trace = header(router.seen[0], "x-anydrip-trace");
    require(!trace.empty() && header(router.seen[1], "x-anydrip-trace") == trace, "Trace id reaches 9Router");
    const auto attempts = named(spans, "router", "attempt");
    require(attempts.size() == 2 && attempts[0]["status"] == "error" && attempts[0]["attempt"] == 1 &&
            attempts[1]["status"] == "ok" && attempts[1]["attempt"] == 2);
    require(named(spans, "input", "queue").size() == 1 && named(spans, "input", "request").size() == 1 &&
            named(spans, "input", "request")[0]["trace"] == trace);

    // Live reconfiguration holds the next request, then releases it without a restart.
    J slow = base;
    slow["input.minGapMs"] = 400;
    gateway.configure(settingsWith(slow));
    const auto started = now();
    Caller paced(io, port, "POST", "/v1/chat/completions", body);
    runUntil(io, [&] { return paced.closed; }, "paced request");
    require(now() - started >= 250, "A new minimum gap applies to the next request");
    gateway.configure(settingsWith(base));
    gateway.pause();
    Caller held(io, port, "POST", "/v1/chat/completions", body);
    runUntil(io, [&] { return gateway.stats()["input"]["queued"] == 1; }, "held request");
    J expiring = base;
    expiring["input.queueWaitMs"] = 1;
    gateway.configure(settingsWith(expiring));
    require(gateway.stats()["input"]["limits"]["queueWaitMs"] == 1);
    gateway.resume();
    runUntil(io, [&] { return held.closed; }, "resumed request");
    require(held.reply.find(" 200 ") != std::string::npos, "An admitted request keeps its own queue deadline");
    gateway.configure(settingsWith(base));

    // Output side: one call, identity headers replaced, 429 reported as observed, never repeated.
    OutputOutcome outcome;
    int completions = 0;
    Server bridge(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()), [&](Peer c) {
        auto target = unitTarget(provider.url() + "/v1/chat/completions");
        target.candidates[0].identity = {{"X-Unit-Client", "server-value"}};
        target.candidates[0].userAgent = "unit-agent/1";
        target.inputModels = {"combo-a"};
        gateway.forward(c, target, [&](const OutputOutcome &result) {
            ++completions;
            outcome = result;
        });
    });
    provider.statuses = {429};
    Caller direct(io, bridge.acceptor.local_endpoint().port(), "POST", "/", body,
                  "X-Unit-Client: forged\r\nCookie: a=b\r\nAuthorization: Bearer incoming\r\n"
                  "X-AnyDrip-Trace: given-trace\r\n");
    runUntil(io, [&] { return direct.closed && completions == 1; }, "forwarded 429");
    require(provider.seen.size() == 1 && outcome.status == 429 && outcome.retryAfterMs == 7000 &&
                outcome.error == "http_429" && direct.reply.find(" 429 ") != std::string::npos,
            "Upstream 429 is reported once and passed through");
    const auto &sent = provider.seen[0];
    require(header(sent, "authorization") == "Bearer unit-key" && header(sent, "x-unit-client") == "server-value" &&
                header(sent, "user-agent") == "unit-agent/1" && header(sent, "cookie").empty() &&
                header(sent, "x-anydrip-trace").empty(),
            "Only server identity and protocol headers reach the provider");
    auto forwarded = named(spans, "output", "forward");
    require(forwarded.size() == 1 && forwarded[0]["trace"] == "given-trace" && !forwarded[0].contains("match") &&
            forwarded[0]["fleet"] == "fleet-unit" && forwarded[0]["provider"] == "member-unit" &&
            forwarded[0]["status"] == "error");

    // Without the header the call stays unlinked: no input request is waiting on 9Router.
    Caller lonely(io, bridge.acceptor.local_endpoint().port(), "POST", "/", body);
    runUntil(io, [&] { return lonely.closed && completions == 2; }, "unlinked forward");
    forwarded = named(spans, "output", "forward");
    require(forwarded.size() == 2 && forwarded[1]["trace"] == "" && !forwarded[1].contains("match"));
    const auto serialized = J(spans).dump() + J(events).dump();
    for (const auto *secret : {"unit-key", "server-value", "incoming", "messages"})
        require(serialized.find(secret) == std::string::npos, std::string("Trace leaked ") + secret);

    const auto diagnostics = gateway.stats();
    require(diagnostics["input"]["queueWait"]["count"] >= 1 && diagnostics["input"]["deadtime"]["count"] >= 1 &&
                diagnostics["input"]["peakActive"] >= 1 && diagnostics["input"]["peakQueued"] >= 1 &&
                diagnostics["router"]["deadtime"]["count"] >= 1 && diagnostics["router"]["totals"]["retried"] >= 1,
            "Input and router diagnostics record queue wait, deadtime, peaks and retry backoff");
    require(diagnostics["input"].contains("ttfb") && diagnostics["router"].contains("ttfb") &&
                diagnostics["output"]["http"].contains("ttfb"),
            "Every hop exposes a first-byte histogram");
    const auto &http = diagnostics["output"]["http"];
    require(http["ttfb"]["count"] <= http["latency"]["count"] &&
                diagnostics["input"]["ttfb"]["count"] <= diagnostics["input"]["latency"]["count"] &&
                diagnostics["router"]["ttfb"]["count"] <= diagnostics["router"]["latency"]["count"],
            "First-byte samples never exceed completed exchanges or attempts");

    runUntil(io, [&] { return !gateway.stats()["series"]["points"].empty(); }, "series point", 3000);
    const auto series = gateway.stats()["series"];
    const auto point = series["points"][0];
    require(series["stepSec"] == 1 && point["usable"] == 3 && point["inRps"].get<double>() > 0 &&
            point["outRps"].get<double>() > 0 && point.contains("p95Ms") && point.contains("queued") &&
            point.contains("active") && point.contains("errors") && point["t"].get<Tick>() > 0);
    require(point.contains("ttfbP95Ms") && point.contains("deadtimeP95Ms") && point.contains("failovers") &&
                point.contains("switches") && point.contains("breakerTrips") && point.contains("retried") &&
                point.contains("peakActive") && point.contains("peakQueued"),
            "Series points carry switching, deadtime and capacity diagnostics");
    J longer = base;
    longer["system.seriesStepSec"] = 2;
    gateway.configure(settingsWith(longer));
    require(gateway.stats()["series"]["points"].empty() && gateway.stats()["series"]["stepSec"] == 2,
            "A new step length must not mix points measured with the old one");
}

// An upstream that sends response headers and one chunk, then closes without finishing the body.
struct TruncatingUpstream {
    tcp::acceptor acceptor;
    std::shared_ptr<tcp::socket> conn;
    std::string request;
    std::array<char, 4096> buf{};
    int hits = 0;
    explicit TruncatingUpstream(asio::io_context &io) : acceptor(io, {tcp::v4(), 0}) { accept(); }
    int port() const { return acceptor.local_endpoint().port(); }
    void accept() {
        acceptor.async_accept([this](auto ec, tcp::socket socket) {
            if (ec)
                return;
            ++hits;
            conn = std::make_shared<tcp::socket>(std::move(socket));
            read();
        });
    }
    void read() {
        conn->async_read_some(asio::buffer(buf), [this](auto ec, std::size_t n) {
            if (ec)
                return;
            request.append(buf.data(), n);
            if (request.find("\r\n\r\n") == std::string::npos)
                return read();
            static const std::string reply = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                                             "Transfer-Encoding: chunked\r\n\r\n6\r\nhello\n\r\n";
            asio::async_write(*conn, asio::buffer(reply), [this](auto, auto) {
                asio::error_code ignored;
                conn->close(ignored); // no terminating chunk: the stream breaks mid-body
            });
        });
    }
};

// Candidate failover inside one exchange: a dead route is absorbed, the next member serves.
void candidateFailover() {
    asio::io_context io;
    Upstream provider(io);
    std::vector<J> events;
    Gateway gateway(io, deadEndpoint(), settingsWith(), {[&](J e) { events.push_back(std::move(e)); }, {}});
    OutputOutcome outcome;
    int completions = 0;
    const auto record = [&](const OutputOutcome &result) {
        ++completions;
        outcome = result;
    };
    OutputTarget target;
    target.fleet = "fleet-unit";
    target.provider = "fleet-unit";
    target.proxyRequired = false;
    OutputCandidate dead;
    dead.member = "member-dead";
    dead.url = "http://127.0.0.1:1/v1/chat/completions";
    dead.credential = "dead-key";
    OutputCandidate live;
    live.member = "member-live";
    live.url = provider.url() + "/v1/chat/completions";
    live.credential = "live-key";
    live.identity = {{"X-Unit-Client", "live-client"}};
    live.userAgent = "live-agent/1";
    target.candidates = {dead, live};
    auto peer = detached(io);
    peer->method = "POST";
    peer->url = "/v1/chat/completions";
    peer->body = R"({"model":"m"})";
    peer->headers = {{"content-type", "application/json"}, {"x-unit-client", "forged"},
                     {"authorization", "Bearer incoming"}};
    gateway.forward(peer, target, record);
    runUntil(io, [&] { return completions == 1; }, "failover to the second candidate");
    require(outcome.attempts == 2 && outcome.tries.size() == 2, "both candidates are recorded");
    const auto http = gateway.stats()["output"]["http"];
    require(http["totals"]["failovers"] == 1 && http["totals"]["switches"] == 1 &&
                http["failover"]["count"] == 1 && http["deadtime"]["count"] >= 1,
            "A candidate switch is counted and its failover latency recorded");
    const auto switched = std::find_if(events.begin(), events.end(),
                                       [](const J &e) { return e.value("event", "") == "failover"; });
    require(switched != events.end() && (*switched)["provider"] == "member-dead" &&
                (*switched)["error"] == "connect" && (*switched)["attempts"] == 1,
            "A candidate switch emits a safe failover event naming the failed member");
    require(outcome.tries[0].member == "member-dead" && outcome.tries[0].error == "connect",
            "the first attempt is blamed on its member");
    require(outcome.tries[1].member == "member-live" && outcome.tries[1].status == 200 &&
                outcome.tries[1].error.empty(),
            "the second attempt served");
    require(outcome.member == "member-live" && outcome.status == 200 && outcome.error.empty(),
            "the outcome names the member that served");
    require(provider.seen.size() == 1, "one upstream call");
    const auto &sent = provider.seen[0];
    require(header(sent, "authorization") == "Bearer live-key" && header(sent, "x-unit-client") == "live-client" &&
                header(sent, "user-agent") == "live-agent/1" && header(sent, "cookie").empty(),
            "identity, credential and user agent come from the serving candidate only");

    // A bad later candidate is skipped with its own attempt; the first candidate is validated up front.
    OutputTarget skip;
    skip.fleet = "fleet-unit";
    skip.provider = "fleet-unit";
    skip.proxyRequired = false;
    OutputCandidate bad = live;
    bad.member = "member-bad";
    bad.credential = "bad key";
    OutputCandidate good = live;
    good.member = "member-good";
    good.credential = "good-key";
    good.identity = {{"X-Unit-Client", "good-client"}};
    skip.candidates = {dead, bad, good};
    auto second = detached(io);
    second->method = "POST";
    second->url = "/v1/chat/completions";
    second->body = R"({"model":"m"})";
    second->headers = {{"content-type", "application/json"}};
    gateway.forward(second, skip, record);
    runUntil(io, [&] { return completions == 2; }, "skip an invalid later candidate");
    require(outcome.attempts == 3 && outcome.tries[1].member == "member-bad" &&
                outcome.tries[1].error == "invalid_candidate" && outcome.member == "member-good" &&
                outcome.status == 200,
            "an invalid later candidate is skipped, not fatal");
    require(header(provider.seen.back(), "authorization") == "Bearer good-key" &&
                header(provider.seen.back(), "x-unit-client") == "good-client",
            "the serving candidate supplies its own headers");
    const auto skipped = gateway.stats()["output"]["http"]["totals"];
    require(skipped["failovers"] == 2 && skipped["switches"] == 2,
            "a skipped invalid candidate is not counted as a switch or a second failover");

    // A service that needs no credential (opencode.ai free models) is called without one.
    OutputTarget open;
    open.fleet = "fleet-unit";
    open.provider = "fleet-unit";
    open.proxyRequired = false;
    OutputCandidate anonymous = live;
    anonymous.member = "member-open";
    anonymous.auth = OutputCandidate::Auth::None;
    anonymous.credential.clear();
    anonymous.identity = {{"X-Unit-Client", "open-client"}};
    open.candidates = {anonymous};
    auto third = detached(io);
    third->method = "POST";
    third->url = "/v1/chat/completions";
    third->body = R"({"model":"m"})";
    third->headers = {{"content-type", "application/json"}, {"authorization", "Bearer incoming"}};
    gateway.forward(third, open, record);
    runUntil(io, [&] { return completions == 3; }, "no-auth candidate");
    require(outcome.status == 200 && outcome.member == "member-open" &&
                header(provider.seen.back(), "authorization").empty() &&
                header(provider.seen.back(), "x-api-key").empty() &&
                header(provider.seen.back(), "x-unit-client") == "open-client",
            "a no-auth candidate reaches the upstream without a credential header");
}

// Once any byte reached the client the exchange is never replayed on another member.
void committedStreamIsNeverReplayed() {
    asio::io_context io;
    TruncatingUpstream broken(io);
    Upstream spare(io);
    Gateway gateway(io, deadEndpoint(), settingsWith(), {});
    OutputOutcome outcome;
    int completions = 0;
    Server bridge(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()), [&](Peer c) {
        OutputTarget target;
        target.fleet = "fleet-unit";
        target.provider = "fleet-unit";
        target.proxyRequired = false;
        OutputCandidate first;
        first.member = "member-broken";
        first.url = "http://127.0.0.1:" + std::to_string(broken.port()) + "/v1/chat/completions";
        first.credential = "broken-key";
        OutputCandidate second;
        second.member = "member-spare";
        second.url = spare.url() + "/v1/chat/completions";
        second.credential = "spare-key";
        target.candidates = {first, second};
        gateway.forward(c, target, [&](const OutputOutcome &result) {
            ++completions;
            outcome = result;
        });
    });
    Caller caller(io, bridge.acceptor.local_endpoint().port(), "POST", "/", R"({"model":"m"})");
    runUntil(io, [&] { return caller.closed && completions == 1; }, "truncated stream");
    require(broken.hits == 1 && spare.seen.empty(), "a committed stream is never replayed on another candidate");
    require(outcome.attempts == 1 && outcome.committed && outcome.member == "member-broken" &&
                (outcome.error == "truncated" || outcome.error == "reset"),
            "the broken stream is reported against the member that served it");
    require(caller.reply.find(" 200 ") != std::string::npos && caller.reply.find("0\r\n\r\n") == std::string::npos,
            "the client sees the stream abort, not a completed body");
}

// A loopback provider that answers each request with a scripted status, body and Retry-After.
struct ScriptedUpstream {
    struct Reply {
        int status = 200;
        std::string body;
        std::string retryAfter;
    };
    Server server;
    std::vector<Headers> seen;
    std::vector<Reply> replies; // consumed per request; the last one repeats
    explicit ScriptedUpstream(asio::io_context &io, std::vector<Reply> script)
        : server(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()), [this](Peer c) {
              seen.push_back(c->headers);
              const Reply reply = replies.size() > 1 ? replies.front() : replies.empty() ? Reply{} : replies.back();
              if (replies.size() > 1)
                  replies.erase(replies.begin());
              c->reply(reply.status, reply.body, "application/json",
                       reply.retryAfter.empty() ? "" : "Retry-After: " + reply.retryAfter + "\r\n");
          }),
          replies(std::move(script)) {}
    int port() { return server.acceptor.local_endpoint().port(); }
    std::string url() { return "http://127.0.0.1:" + std::to_string(port()); }
};

// A loopback upstream that sends a response head and then stalls without a body.
struct StallingUpstream {
    Server server;
    int hits = 0;
    explicit StallingUpstream(asio::io_context &io, bool headers)
        : server(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()), [this, headers](Peer c) {
              ++hits;
              if (headers)
                  c->send("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 64\r\n\r\n");
          }) {}
    int port() { return server.acceptor.local_endpoint().port(); }
    std::string url() { return "http://127.0.0.1:" + std::to_string(port()); }
};

// A loopback upstream that sends a complete head and closes before any body byte.
struct TruncatedHeadUpstream {
    Server server;
    int hits = 0;
    explicit TruncatedHeadUpstream(asio::io_context &io)
        : server(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()), [this](Peer c) {
              ++hits;
              c->send("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 64\r\n\r\n");
              c->end();
          }) {}
    int port() { return server.acceptor.local_endpoint().port(); }
    std::string url() { return "http://127.0.0.1:" + std::to_string(port()); }
};

// A member that sends headers and then stalls must not pin the client: the head is held until the
// first body byte, and the first-byte timeout fails over to the next candidate.
void slowHeadFailover() {
    asio::io_context io;
    StallingUpstream stalled(io, true);
    Upstream live(io);
    const J patch = {{"router.firstByteTimeoutSec", 1}, {"router.providerCallTimeoutSec", 10}};
    Gateway gateway(io, deadEndpoint(), settingsWith(patch), {});
    OutputOutcome outcome;
    int completions = 0;
    Server bridge(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()), [&](Peer c) {
        OutputTarget target;
        target.fleet = "fleet-unit";
        target.provider = "fleet-unit";
        target.proxyRequired = false;
        OutputCandidate first;
        first.member = "member-stalled";
        first.url = stalled.url() + "/v1/chat/completions";
        first.credential = "stalled-key";
        OutputCandidate second;
        second.member = "member-live";
        second.url = live.url() + "/v1/chat/completions";
        second.credential = "live-key";
        target.candidates = {first, second};
        gateway.forward(c, target, [&](const OutputOutcome &result) {
            ++completions;
            outcome = result;
        });
    });
    Caller caller(io, bridge.acceptor.local_endpoint().port(), "POST", "/", R"({"model":"m"})");
    const Tick started = now();
    runUntil(io, [&] { return caller.closed && completions == 1; }, "stalled head fails over", 5000);
    const Tick elapsed = now() - started;
    require(stalled.hits == 1 && live.seen.size() == 1, "the stalled member is tried once and the next serves");
    require(outcome.attempts == 2 && outcome.tries.size() == 2 && outcome.member == "member-live" &&
                outcome.status == 200 && outcome.error.empty(),
            "the outcome names the member that served after the first-byte timeout");
    require(outcome.tries[0].member == "member-stalled" && outcome.tries[0].error == "timeout" &&
                outcome.tries[0].status == 504 && outcome.tries[0].established && !outcome.tries[0].proxyFailure,
            "the stalled attempt is recorded as a timeout");
    require(elapsed >= 900 && elapsed < 4000, "the first-byte timeout bounds the wait");
    require(caller.reply.find(" 200 ") != std::string::npos && caller.reply.find("choices") != std::string::npos &&
                caller.reply.find("Content-Length: 64") == std::string::npos,
            "the client only sees the serving member's response, never the stalled head");
}

// A head that closes before any body byte is not committed either: the next candidate serves.
void truncatedHeadFailover() {
    asio::io_context io;
    TruncatedHeadUpstream broken(io);
    Upstream live(io);
    Gateway gateway(io, deadEndpoint(), settingsWith(), {});
    OutputOutcome outcome;
    int completions = 0;
    Server bridge(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()), [&](Peer c) {
        OutputTarget target;
        target.fleet = "fleet-unit";
        target.provider = "fleet-unit";
        target.proxyRequired = false;
        OutputCandidate first;
        first.member = "member-truncated";
        first.url = broken.url() + "/v1/chat/completions";
        first.credential = "broken-key";
        OutputCandidate second;
        second.member = "member-live";
        second.url = live.url() + "/v1/chat/completions";
        second.credential = "live-key";
        target.candidates = {first, second};
        gateway.forward(c, target, [&](const OutputOutcome &result) {
            ++completions;
            outcome = result;
        });
    });
    Caller caller(io, bridge.acceptor.local_endpoint().port(), "POST", "/", R"({"model":"m"})");
    const Tick started = now();
    runUntil(io, [&] { return caller.closed && completions == 1; }, "truncated head fails over", 3000);
    const Tick elapsed = now() - started;
    require(broken.hits == 1 && live.seen.size() == 1, "the truncated member is tried once and the next serves");
    require(outcome.attempts == 2 && outcome.member == "member-live" && outcome.status == 200 &&
                outcome.tries[0].error == "truncated" && outcome.tries[0].status == 502,
            "a head closed before the body fails over immediately");
    require(elapsed < 1000, "the truncated head fails over without waiting for a timeout");
    require(caller.reply.find(" 200 ") != std::string::npos && caller.reply.find("choices") != std::string::npos &&
                caller.reply.find("Content-Length: 64") == std::string::npos,
            "the client never sees the truncated head");
}

// Bodyless responses still commit when the exchange completes.
void emptyBodyResponsesCommit() {
    asio::io_context io;
    ScriptedUpstream noContent(io, {{204, "", ""}});
    ScriptedUpstream emptyOk(io, {{200, "", ""}});
    Gateway gateway(io, deadEndpoint(), settingsWith(), {});
    OutputOutcome outcome;
    int completions = 0;
    auto targetFor = [](const std::string &url) {
        OutputTarget target;
        target.fleet = "fleet-unit";
        target.provider = "fleet-unit";
        target.proxyRequired = false;
        OutputCandidate c;
        c.member = "member-empty";
        c.url = url + "/v1/chat/completions";
        c.credential = "empty-key";
        target.candidates = {c};
        return target;
    };
    Server bridge(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()), [&](Peer c) {
        gateway.forward(c, targetFor(completions == 0 ? noContent.url() : emptyOk.url()),
                        [&](const OutputOutcome &result) {
                            ++completions;
                            outcome = result;
                        });
    });
    Caller first(io, bridge.acceptor.local_endpoint().port(), "POST", "/", R"({"model":"m"})");
    runUntil(io, [&] { return first.closed && completions == 1; }, "204 response commits");
    require(outcome.status == 204 && outcome.error.empty() && first.reply.find(" 204 ") != std::string::npos,
            "a bodyless 204 still reaches the client");
    Caller second(io, bridge.acceptor.local_endpoint().port(), "POST", "/", R"({"model":"m"})");
    runUntil(io, [&] { return second.closed && completions == 2; }, "empty 200 response commits");
    require(outcome.status == 200 && outcome.error.empty() && second.reply.find(" 200 ") != std::string::npos &&
                second.reply.find("0\r\n\r\n") != std::string::npos,
            "a 200 with no body commits and terminates the chunked response");
}

// The exchange has one total budget: a second candidate only gets what the first did not spend.
void totalBudgetAcrossCandidates() {
    asio::io_context io;
    StallingUpstream first(io, false);
    StallingUpstream second(io, false);
    Gateway gateway(io, deadEndpoint(), settingsWith({{"router.firstByteTimeoutSec", 1}}), {});
    OutputOutcome outcome;
    int completions = 0;
    OutputTarget target;
    target.fleet = "fleet-unit";
    target.provider = "fleet-unit";
    target.proxyRequired = false;
    target.timeoutMs = 1300;
    OutputCandidate a;
    a.member = "member-a";
    a.url = first.url() + "/v1/chat/completions";
    a.credential = "a-key";
    OutputCandidate b;
    b.member = "member-b";
    b.url = second.url() + "/v1/chat/completions";
    b.credential = "b-key";
    target.candidates = {a, b};
    auto peer = detached(io);
    peer->method = "POST";
    peer->url = "/v1/chat/completions";
    peer->body = R"({"model":"m"})";
    peer->headers = {{"content-type", "application/json"}};
    const Tick started = now();
    gateway.forward(peer, target, [&](const OutputOutcome &result) {
        ++completions;
        outcome = result;
    });
    runUntil(io, [&] { return completions == 1; }, "total budget bounds candidate attempts", 4000);
    const Tick elapsed = now() - started;
    require(outcome.attempts == 2 && outcome.error == "timeout" && outcome.status == 504,
            "the exchange ends as a timeout after the shared budget");
    require(outcome.tries.size() == 2 && outcome.tries[1].ms < 800,
            "the second attempt only gets the remaining budget, not a fresh timeout");
    require(elapsed < 2200, "the whole exchange stays near the target budget");
}

// A bridge rejection reports its outcome so a probe that never ran can be retried.
void rejectDeliversOutcome() {
    asio::io_context io;
    Gateway gateway(io, deadEndpoint(), settingsWith(), {});
    OutputTarget target;
    target.fleet = "fleet-unit";
    target.provider = "fleet-unit";
    target.proxyRequired = false;
    OutputCandidate c;
    c.member = "member-probe";
    c.url = "http://127.0.0.1:1/v1/chat/completions";
    c.credential = "probe-key";
    target.candidates = {c};
    auto peer = detached(io);
    peer->method = "POST";
    peer->url = "/v1/chat/completions";
    peer->body = R"({"model":"m"})";
    peer->headers = {{"content-type", "application/json"}};
    OutputOutcome outcome;
    int completions = 0;
    gateway.reject(peer, target, "proxy_unavailable", 503, 0, [&](const OutputOutcome &result) {
        ++completions;
        outcome = result;
    });
    require(completions == 1 && outcome.error == "proxy_unavailable" && outcome.status == 503 &&
                outcome.member == "member-probe" && outcome.attempts == 0 && !outcome.established &&
                !outcome.cancelled,
            "a bridge rejection reports its outcome so a probe can be retried");
    require(peer->sent, "the rejection still answers the client");
}

// A refusal (401/403/429) is the member's verdict, not a proxy failure: the relay tries the next
// candidate while nothing reached the client, and returns the last refusal verbatim when every
// candidate is refused.
void refusalFailover() {
    asio::io_context io;
    ScriptedUpstream limited(io, {{429, R"({"error":"limited"})", "7"}});
    ScriptedUpstream forbidden(io, {{403, R"({"error":"forbidden"})", ""}});
    ScriptedUpstream unauthorized(io, {{401, R"({"error":"unauthorized"})", ""}});
    ScriptedUpstream healthy(io, {{200, Upstream::good, ""}});
    ScriptedUpstream firstRefusal(io, {{429, R"({"error":"first-refusal"})", "7"}});
    ScriptedUpstream secondRefusal(io, {{429, R"({"error":"second-refusal"})", "3"}});
    ScriptedUpstream thirdRefusal(io, {{429, R"({"error":"third-refusal"})", "9"}});
    std::vector<J> events;
    const J patch = {{"system.seriesStepSec", 1}, {"system.seriesPoints", 10}};
    Gateway gateway(io, deadEndpoint(), settingsWith(patch), {[&](J e) { events.push_back(std::move(e)); }, {}});
    OutputOutcome outcome;
    int completions = 0;
    const auto record = [&](const OutputOutcome &result) {
        ++completions;
        outcome = result;
    };
    auto candidate = [](const std::string &member, const std::string &url) {
        OutputCandidate c;
        c.member = member;
        c.url = url + "/v1/chat/completions";
        c.credential = member + "-key";
        c.identity = {{"X-Unit-Client", member + "-client"}};
        return c;
    };
    auto targetFor = [&](std::vector<OutputCandidate> candidates) {
        OutputTarget target;
        target.fleet = "fleet-unit";
        target.provider = "fleet-unit";
        target.proxyRequired = false;
        target.candidates = std::move(candidates);
        return target;
    };
    auto peer = [&] {
        auto p = detached(io);
        p->method = "POST";
        p->url = "/v1/chat/completions";
        p->body = R"({"model":"m"})";
        p->headers = {{"content-type", "application/json"}};
        return p;
    };

    // 429 on the first member: the second member serves, and the refusal is recorded against the first.
    gateway.forward(peer(), targetFor({candidate("member-limited", limited.url()),
                                       candidate("member-healthy", healthy.url())}), record);
    runUntil(io, [&] { return completions == 1; }, "429 failover to a healthy candidate");
    require(outcome.attempts == 2 && outcome.tries.size() == 2 && outcome.member == "member-healthy" &&
                outcome.status == 200 && outcome.error.empty() && outcome.retryAfterMs == 0,
            "a 429 on one member fails over to the next member");
    require(outcome.tries[0].member == "member-limited" && outcome.tries[0].status == 429 &&
                outcome.tries[0].error == "http_429" && outcome.tries[0].retryAfterMs == 7000,
            "the refused member is recorded with its status and Retry-After");
    require(limited.seen.size() == 1 && healthy.seen.size() == 1 &&
                header(limited.seen[0], "authorization") == "Bearer member-limited-key" &&
                header(limited.seen[0], "x-unit-client") == "member-limited-client" &&
                header(healthy.seen[0], "authorization") == "Bearer member-healthy-key" &&
                header(healthy.seen[0], "x-unit-client") == "member-healthy-client",
            "each candidate sends its own credential and identity");
    const auto switched = std::find_if(events.begin(), events.end(), [](const J &e) {
        return e.value("event", "") == "failover" && e.value("provider", "") == "member-limited";
    });
    require(switched != events.end() && (*switched)["error"] == "http_429" && (*switched)["status"] == 429,
            "a refusal failover emits a failover event naming the refused member");

    // A second refusal keeps moving: one exchange can record several switches.
    gateway.forward(peer(), targetFor({candidate("member-limited", limited.url()),
                                       candidate("member-forbidden", forbidden.url()),
                                       candidate("member-healthy", healthy.url())}), record);
    runUntil(io, [&] { return completions == 2; }, "429 then 403 failover to a healthy candidate");
    require(outcome.attempts == 3 && outcome.tries.size() == 3 && outcome.member == "member-healthy" &&
                outcome.status == 200 && outcome.tries[0].status == 429 && outcome.tries[1].status == 403 &&
                outcome.tries[1].error == "http_403" && outcome.tries[1].member == "member-forbidden",
            "a 403 after a 429 also fails over to the next member");

    // A 401 is the same kind of member refusal.
    gateway.forward(peer(), targetFor({candidate("member-unauthorized", unauthorized.url()),
                                       candidate("member-healthy", healthy.url())}), record);
    runUntil(io, [&] { return completions == 3; }, "401 failover to a healthy candidate");
    require(outcome.attempts == 2 && outcome.member == "member-healthy" && outcome.status == 200 &&
                outcome.tries[0].status == 401 && outcome.tries[0].error == "http_401",
            "a 401 on one member fails over to the next member");

    // Every candidate refused: the last refusal's status, body and Retry-After reach 9Router verbatim.
    Server bridge(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()), [&](Peer c) {
        gateway.forward(c, targetFor({candidate("member-first", firstRefusal.url()),
                                      candidate("member-second", secondRefusal.url())}),
                        [&](const OutputOutcome &result) {
                            ++completions;
                            outcome = result;
                        });
    });
    Caller caller(io, bridge.acceptor.local_endpoint().port(), "POST", "/", R"({"model":"m"})");
    runUntil(io, [&] { return caller.closed && completions == 4; }, "all candidates refused");
    require(outcome.attempts == 2 && outcome.status == 429 && outcome.error == "http_429" &&
                outcome.member == "member-second" && outcome.retryAfterMs == 3000,
            "when every candidate is refused the last refusal is reported");
    require(caller.reply.find(" 429 ") != std::string::npos &&
                caller.reply.find("Retry-After: 3") != std::string::npos &&
                caller.reply.find(R"({"error":"second-refusal"})") != std::string::npos &&
                caller.reply.find("first-refusal") == std::string::npos,
            "the last refusal's status, body and Retry-After reach 9Router verbatim");

    // The candidate budget caps how many members one exchange may try.
    J capped = patch;
    capped["output.candidatesPerRequest"] = 2;
    gateway.configure(settingsWith(capped));
    gateway.forward(peer(), targetFor({candidate("member-first", firstRefusal.url()),
                                       candidate("member-second", secondRefusal.url()),
                                       candidate("member-third", thirdRefusal.url())}), record);
    runUntil(io, [&] { return completions == 5; }, "candidate budget stops after two refusals");
    require(outcome.attempts == 2 && outcome.member == "member-second" && outcome.status == 429 &&
                outcome.retryAfterMs == 3000 && thirdRefusal.seen.empty(),
            "output.candidatesPerRequest bounds the refusal failover");

    const auto http = gateway.stats()["output"]["http"];
    require(http["totals"]["failovers"] == 5 && http["totals"]["switches"] == 6 &&
                http["failover"]["count"] == 5,
            "failovers counts exchanges that failed over; switches counts candidate switches");
    runUntil(io, [&] {
        const auto points = gateway.stats()["series"]["points"];
        Tick failovers = 0, switches = 0;
        for (const auto &point : points) {
            failovers += point["failovers"].get<Tick>();
            switches += point["switches"].get<Tick>();
        }
        return failovers == 5 && switches == 6;
    }, "series failover and switch counts", 5000);
}

void retryWait() {
    // Configured 350 ms base: a fast 503 retries after the 25 ms floor, a 100 ms failure after
    // 100 ms, a slow timeout after the full 350 ms, and a 429 keeps the configured wait.
    require(retryWaitMs(350, 1, 2, 503) == 25, "fast failure retries at the floor");
    require(retryWaitMs(350, 1, 100, 502) == 100, "failure time paces the retry");
    require(retryWaitMs(350, 1, 5000, 0) == 350, "slow failure waits the configured delay");
    require(retryWaitMs(350, 2, 2, 503) == 50, "the floor doubles with each retry");
    require(retryWaitMs(350, 2, 5000, 504) == 700, "the configured delay doubles with each retry");
    require(retryWaitMs(350, 1, 2, 429) == 350, "a 429 keeps the configured wait");
    require(retryWaitMs(10, 1, 2, 503) == 10, "a small configured delay is never shortened");
}

// A single in-flight input request is the only permitted basis for an inferred link.
void inferredCorrelation() {
    asio::io_context io;
    std::vector<J> spans;
    std::vector<Peer> parked;
    Server router(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()),
                  [&](Peer c) { parked.push_back(c); });
    Gateway gateway(io, {"http://127.0.0.1:" + std::to_string(router.acceptor.local_endpoint().port()), "", 64},
                    settingsWith(), {{}, [&](J s) { spans.push_back(std::move(s)); }});
    auto send = [&] {
        auto peer = detached(io);
        peer->method = "POST";
        peer->url = "/v1/chat/completions";
        peer->headers = {{"content-type", "application/json"}};
        peer->body = R"({"model":"combo-a"})";
        gateway.submit(peer);
    };
    auto forward = [&](const std::string &model) {
        auto target = unitTarget("http://127.0.0.1:1/models");
        target.inputModels = {model};
        auto peer = detached(io);
        peer->method = "GET";
        return gateway.forward(peer, target);
    };
    send();
    runUntil(io, [&] { return gateway.stats()["input"]["active"] == 1; }, "active input");
    const auto only = forward("combo-a");
    require(only.inferred && only.trace == gateway.stats()["input"]["requests"][0]["id"].get<std::string>());
    require(forward("another-combo").trace.empty(), "A different model is not a candidate");
    send();
    runUntil(io, [&] { return gateway.stats()["input"]["active"] == 2; }, "second active input");
    require(forward("combo-a").trace.empty(), "Two candidates must stay unlinked");
}

// A failing router attempt trips its circuit; the trip and the retry backoff are counted.
void breakerTrips() {
    asio::io_context io;
    Upstream router(io);
    const J patch = {{"router.retries", 1}, {"router.retryDelayMs", 5}, {"router.breakerFailures", 1},
                     {"router.breakerPauseMs", 40}, {"input.minGapMs", 0}, {"input.deadlineMs", 5000}};
    Gateway gateway(io, {router.url(), "", 64}, settingsWith(patch), {});
    Server front(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()),
                 [&](Peer c) { gateway.submit(c); });
    router.statuses = {503};
    Caller first(io, front.acceptor.local_endpoint().port(), "POST", "/v1/chat/completions",
                 R"({"model":"breaker-model","messages":[]})");
    runUntil(io, [&] { return first.closed; }, "breaker trip and retry");
    require(first.reply.find(" 200 ") != std::string::npos && router.seen.size() == 2,
            "The retry after a breaker trip still serves");
    auto stats = gateway.stats();
    require(stats["router"]["totals"]["breakerTrips"] >= 1, "A breaker trip is counted");
    require(stats["router"]["deadtime"]["count"] >= 1 && stats["router"]["totals"]["retried"] == 1,
            "Retry backoff is recorded as router deadtime");
    // Without a retry the circuit stays open long enough to be listed.
    J open = patch;
    open["router.retries"] = 0;
    open["router.breakerPauseMs"] = 5000;
    gateway.configure(settingsWith(open));
    router.statuses = {503};
    Caller second(io, front.acceptor.local_endpoint().port(), "POST", "/v1/chat/completions",
                  R"({"model":"breaker-model-2","messages":[]})");
    runUntil(io, [&] { return second.closed; }, "open circuit");
    stats = gateway.stats();
    require(stats["router"]["totals"]["breakerTrips"] >= 2 && !stats["router"]["circuits"].empty(),
            "An open circuit is listed with its scope and remaining wait");
}

// Priority preemption when the queue is full and load shedding once the queue has waited too long.
void priorityAndShedding() {
    asio::io_context io;
    const J base = {{"input.queueSize", 1}, {"input.clientPriority", {{"low", 1}, {"high", 5}}},
                    {"input.maxPerSecond", 0}, {"input.maxPerMinute", 0}};
    Gateway gateway(io, deadEndpoint(), settingsWith(base), {});
    gateway.pause();
    auto submit = [&](const std::string &harness) {
        auto peer = detached(io);
        peer->method = "POST";
        peer->url = "/v1/chat/completions";
        peer->headers = {{"x-anydrip-harness", harness}, {"content-type", "application/json"}};
        peer->body = R"({"model":"lab/x"})";
        gateway.submit(peer);
        return peer;
    };
    auto rejections = [&](const std::string &code) {
        const J rows = gateway.stats()["input"]["rejections"];
        for (const auto &row : rows)
            if (row["code"] == code)
                return row["count"].get<int>();
        return 0;
    };
    auto low = submit("low");
    require(gateway.stats()["input"]["queued"] == 1, "low priority queued");
    auto high = submit("high");
    auto input = gateway.stats()["input"];
    require(input["queued"] == 1, "A higher priority request preempts the lowest priority waiting one");
    require(rejections("preempted") == 1, "The preempted request is counted as rejected");
    require(low->sent, "The preempted request is answered with overload");
    require(!high->sent, "The higher priority request stays queued");
    require(input["limits"]["preemptOnFull"] == true && input["limits"]["shedAfterMs"] == 0,
            "Queue policy is observable");

    // Equal priority never preempts: the queue stays full and the newcomer is refused.
    auto equal = submit("low");
    require(rejections("queue_full") == 1 && equal->sent && !high->sent && gateway.stats()["input"]["queued"] == 1,
            "Equal priority never preempts");

    // Load shedding: once the oldest queued request is old enough, a normal-priority newcomer is
    // refused at once while a high-priority one is still admitted.
    J shedding = base;
    shedding["input.queueSize"] = 4;
    shedding["input.shedAfterMs"] = 1;
    gateway.configure(settingsWith(shedding));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    auto shed = submit("normal");
    require(rejections("shed") == 1 && shed->sent, "A normal request is shed when the queue is old");
    auto important = submit("high");
    require(!important->sent && gateway.stats()["input"]["queued"] == 2,
            "A high-priority request is still admitted while shedding");
    gateway.resume();
    runUntil(io, [&] { return gateway.stats()["input"]["queued"] == 0; }, "queue drains");
}

// Circuit breaker: a single half-open probe after the pause, exponential backoff on failure,
// and a successful probe closes the circuit.
void breakerHalfOpen() {
    asio::io_context io;
    Upstream router(io);
    const J base = {{"router.breakerFailures", 1}, {"router.breakerPauseMs", 200},
                    {"router.breakerMaxPauseMs", 800}, {"router.retries", 0},
                    {"input.deadlineMs", 3000}, {"input.maxPerSecond", 0}, {"input.maxPerMinute", 0}};
    Gateway gateway(io, {router.url(), "", 64}, settingsWith(base), {});
    Server front(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()),
                 [&](Peer c) { gateway.submit(c); });
    const int port = front.acceptor.local_endpoint().port();
    const std::string body = R"({"model":"lab/x","messages":[]})";
    auto circuit = [&]() -> J {
        const J rows = gateway.stats()["router"]["circuits"];
        for (const auto &row : rows)
            if (row["scope"] == "provider:lab")
                return row;
        return J();
    };
    router.statuses = {503, 503, 200, 200};
    Caller first(io, port, "POST", "/v1/chat/completions", body);
    runUntil(io, [&] { return first.closed; }, "first failure opens the circuit");
    require(first.reply.find(" 503 ") != std::string::npos && router.seen.size() == 1, "first 503 reaches 9Router");
    auto open = circuit();
    require(!open.is_null() && open["opens"] == 1 && open["blockedMs"].get<Tick>() > 0 &&
                !open["probing"].get<bool>(),
            "the breaker opens with the first pause");

    // Wait for the pause to expire, then the next request is the single half-open probe.
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    Caller probe(io, port, "POST", "/v1/chat/completions", body);
    runUntil(io, [&] { return probe.closed; }, "failed probe");
    require(probe.reply.find(" 503 ") != std::string::npos && router.seen.size() == 2, "the probe reaches 9Router");
    auto reopened = circuit();
    require(!reopened.is_null() && reopened["opens"] == 2 && reopened["blockedMs"].get<Tick>() > 200,
            "a failed probe reopens with a doubled pause");

    // A request arriving during the doubled pause waits for it, then probes and succeeds.
    const auto before = now();
    Caller recovered(io, port, "POST", "/v1/chat/completions", body);
    runUntil(io, [&] { return recovered.closed; }, "recovered probe");
    require(recovered.reply.find(" 200 ") != std::string::npos && router.seen.size() == 3, "the next probe succeeds");
    require(now() - before >= 300, "the doubled pause held the next probe back");
    require(circuit().is_null(), "a successful probe closes the circuit");
    Caller after(io, port, "POST", "/v1/chat/completions", body);
    runUntil(io, [&] { return after.closed; }, "closed circuit");
    require(after.reply.find(" 200 ") != std::string::npos && router.seen.size() == 4,
            "traffic flows normally once closed");
}
// A 429/503 Retry-After is the answering member's wait, not a reason to keep the provider circuit
// shut for hours: the block is capped to router.breakerPauseMs, while a shorter wait is kept.
void retryAfterCircuit() {
    asio::io_context io;
    ScriptedUpstream router(io, {{429, R"({"error":"quota"})", "3600"}, {200, Upstream::good, ""}});
    const J base = {{"router.breakerFailures", 40}, {"router.breakerPauseMs", 100},
                    {"router.retries", 0}, {"input.deadlineMs", 5000}, {"input.queueWaitMs", 5000},
                    {"input.maxPerSecond", 0}, {"input.maxPerMinute", 0}};
    Gateway gateway(io, {router.url(), "", 64}, settingsWith(base), {});
    Server front(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()),
                 [&](Peer c) { gateway.submit(c); });
    const int port = front.acceptor.local_endpoint().port();
    const std::string body = R"({"model":"lab/x","messages":[]})";
    auto circuit = [&]() -> J {
        const J rows = gateway.stats()["router"]["circuits"];
        for (const auto &row : rows)
            if (row["scope"] == "provider:lab")
                return row;
        return J();
    };
    Caller first(io, port, "POST", "/v1/chat/completions", body);
    runUntil(io, [&] { return first.closed; }, "429 with a long Retry-After");
    require(first.reply.find(" 429 ") != std::string::npos &&
                first.reply.find("Retry-After: 3600") != std::string::npos,
            "the provider's 429 and Retry-After reach the client verbatim");
    const auto open = circuit();
    require(!open.is_null() && open["blockedMs"].get<Tick>() > 0 && open["blockedMs"].get<Tick>() <= 100,
            "a long Retry-After is capped to router.breakerPauseMs on the provider circuit");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    Caller second(io, port, "POST", "/v1/chat/completions", body);
    runUntil(io, [&] { return second.closed; }, "re-check after the breaker pause");
    require(second.reply.find(" 200 ") != std::string::npos && router.seen.size() == 2,
            "the circuit re-checks after the breaker pause instead of waiting out the Retry-After");

    // A Retry-After shorter than the breaker pause is still honoured exactly.
    asio::io_context shortIo;
    ScriptedUpstream shortRouter(shortIo, {{429, R"({"error":"quota"})", "1"}, {200, Upstream::good, ""}});
    J patient = base;
    patient["router.breakerPauseMs"] = 5000;
    Gateway shortGateway(shortIo, {shortRouter.url(), "", 64}, settingsWith(patient), {});
    Server shortFront(shortIo, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()),
                      [&](Peer c) { shortGateway.submit(c); });
    Caller shortFirst(shortIo, shortFront.acceptor.local_endpoint().port(), "POST", "/v1/chat/completions", body);
    runUntil(shortIo, [&] { return shortFirst.closed; }, "429 with a short Retry-After");
    const J rows = shortGateway.stats()["router"]["circuits"];
    require(rows.size() == 1 && rows[0]["scope"] == "provider:lab" && rows[0]["blockedMs"].get<Tick>() > 500,
            "a Retry-After shorter than the breaker pause is not truncated");
}

// opencode.ai's free tier (V2) rejects anything that does not look like its own CLI: the
// /inference/v1 path, OpenCode session headers, stream+store, tool stubs and an <env> block.
void eventFraming() {
    const std::string cr = std::string(1, char(13)), lf = std::string(1, char(10));
    const std::string crlf = cr + lf;
    const std::string event = R"(data: {"choices":[{"delta":{"content":"hi"}}]})";
    Events split(4096);
    split.feed(event + cr);
    split.feed("");
    split.feed(lf + cr);
    split.feed("");
    split.feed(lf);
    split.feed("data: [DONE]" + crlf + crlf);
    require(split.finish(true).empty() && split.meaningful, "CRLF split across empty chunks parses");
    Events bom(4096);
    bom.feed(std::string{static_cast<char>(0xef), static_cast<char>(0xbb)});
    bom.feed(std::string{static_cast<char>(0xbf)} + event + lf + lf + "data: [DONE]" + lf + lf);
    require(bom.finish(true).empty() && bom.meaningful, "BOM split across chunks is stripped");
    Events chunked(4096);
    const std::string stream = event + crlf + crlf + R"(data: {"choices":[{"delta":{"content":"y"}}]})" +
                               crlf + crlf + "data: [DONE]" + lf + lf;
    for (std::size_t i = 0; i < stream.size(); i += 3)
        chunked.feed(std::string_view(stream).substr(i, 3));
    require(chunked.finish(true).empty() && chunked.meaningful, "chunked CRLF stream parses");
    Events oversized(16);
    oversized.feed("data: " + std::string(100000, 'x'));
    require(oversized.error == "event_too_large", "oversized line without newline is bounded");
}

void headerCase() {
    const Headers mixed = {{"Connection", "keep-alive, X-Custom"}};
    const auto h = hop(mixed);
    require(h.contains("X-CUSTOM") && h.contains("Keep-Alive") && h.contains("HOST") && !h.contains("Content-Type"),
            "hop header matching is case-insensitive");
    require(equalsLower("Content-Type", "content-type") && startsWithLower("X-AnyDrip-Trace", "x-anydrip-") &&
                !startsWithLower("X-AnyDrip", "x-anydrip-"), "case-insensitive prefix/equality helpers");
}

void clientCoalescing() {
    asio::io_context io;
    tcp::acceptor acceptor(io, {tcp::v4(), 0});
    tcp::socket clientSocket(io);
    clientSocket.connect({asio::ip::make_address("127.0.0.1"), acceptor.local_endpoint().port()});
    tcp::socket peer(io);
    acceptor.accept(peer);
    auto client = std::make_shared<Client>(std::move(clientSocket));
    const std::string crlf = std::string(1, char(13)) + char(10);
    const std::string head = "HTTP/1.1 200 OK" + crlf + "Transfer-Encoding: chunked" + crlf + crlf;
    client->send(head);
    require(client->out.size() == 1 && client->queued == head.size(), "first send starts writing");
    client->send("chunk-a");
    require(client->out.size() == 2 && client->out.back() == "chunk-a", "second send queues behind the write");
    client->send("chunk-b");
    require(client->out.size() == 2 && client->out.back() == "chunk-achunk-b", "later sends coalesce into the tail");
    client->chunk("hello");
    client->chunk("world");
    const std::string expectedTail = "chunk-achunk-b5" + crlf + "hello" + crlf + "5" + crlf + "world" + crlf;
    require(client->out.size() == 2 && client->out.back() == expectedTail, "chunk frames coalesce into the tail");
    require(client->queued == head.size() + expectedTail.size(), "queued bytes track coalesced output");
    client->end();
    std::string received;
    std::array<char, 4096> buf{};
    std::function<void()> read = [&] {
        peer.async_read_some(asio::buffer(buf), [&](auto ec, std::size_t n) {
            received.append(buf.data(), n);
            if (!ec)
                read();
        });
    };
    read();
    runUntil(io, [&] { return received.size() >= head.size() + expectedTail.size(); }, "coalesced output reaches peer");
    require(received == head + expectedTail, "coalesced bytes preserve order and framing");
    peer.close();
    runUntil(io, [&] { return client->closed; }, "client closes after peer closes");
}

void exchangeReuse() {
    asio::io_context io;
    CurlLoop loop(io);
    require(loop.share() != nullptr, "curl loop exposes shared DNS/TLS cache");
    Exchange exchange;
    exchange.client = detached(io);
    exchange.client->method = "GET";
    exchange.policy.mode = StreamMode::Passthrough;
    auto first = exchange.prepare("http://127.0.0.1:1/", 100, 100);
    require(first != nullptr && exchange.start(loop, [](CURLcode) {}), "first exchange starts");
    exchange.stop(loop);
    auto second = exchange.prepare("http://127.0.0.1:1/", 100, 100);
    require(second == first, "easy handle reused across attempts");
    require(exchange.start(loop, [](CURLcode) {}), "reused exchange starts");
    exchange.stop(loop);
    exchange.release();
}

void limitsRefresh() {
    asio::io_context io;
    std::vector<Peer> parked;
    Server router(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()),
                  [&](Peer c) { parked.push_back(c); });
    Gateway gateway(io, {"http://127.0.0.1:" + std::to_string(router.acceptor.local_endpoint().port()), "", 64},
                    settingsWith(), {});
    gateway.pause();
    auto submit = [&] {
        auto peer = detached(io);
        peer->method = "POST";
        peer->url = "/v1/chat/completions";
        peer->headers = {{"content-type", "application/json"}};
        peer->body = R"({"model":"lab/limited"})";
        gateway.submit(peer);
        return peer;
    };
    submit();
    submit();
    require(gateway.stats()["input"]["queued"] == 2, "two jobs queued before configure");
    gateway.configure(settingsWith({{"input.rules", {{"model:lab/limited", {{"active", 1}}}}}}));
    gateway.resume();
    runUntil(io, [&] { return gateway.stats()["input"]["active"] == 1; }, "first limited job active");
    for (int i = 0; i < 5; ++i)
        io.run_one_for(std::chrono::milliseconds(5));
    auto stats = gateway.stats();
    require(stats["input"]["active"] == 1 && stats["input"]["queued"] == 1,
            "configured model limit applies to an already queued job");
    for (const auto &row : stats["input"]["requests"])
        gateway.cancel(row["id"].get<std::string>());
    runUntil(io, [&] { return gateway.stats()["input"]["queued"] == 0 && gateway.stats()["input"]["active"] == 0; },
             "limited jobs cancelled");
}

void inferredCorrelationByModel() {
    asio::io_context io;
    std::vector<Peer> parked;
    Server router(io, "127.0.0.1", 0, 64, HttpLimits::from(Settings::defaults()),
                  [&](Peer c) { parked.push_back(c); });
    Gateway gateway(io, {"http://127.0.0.1:" + std::to_string(router.acceptor.local_endpoint().port()), "", 64},
                    settingsWith(), {});
    auto send = [&](const std::string &model) {
        auto peer = detached(io);
        peer->method = "POST";
        peer->url = "/v1/chat/completions";
        peer->headers = {{"content-type", "application/json"}};
        peer->body = R"({"model":")" + model + R"("})";
        gateway.submit(peer);
    };
    auto forward = [&](const std::string &model) {
        auto target = unitTarget("http://127.0.0.1:1/models");
        target.inputModels = {model};
        auto peer = detached(io);
        peer->method = "GET";
        return gateway.forward(peer, target);
    };
    send("combo-a");
    runUntil(io, [&] { return gateway.stats()["input"]["active"] == 1; }, "first model active");
    send("combo-b");
    runUntil(io, [&] { return gateway.stats()["input"]["active"] == 2; }, "second model active");
    const auto matched = forward("combo-a");
    require(matched.inferred && !matched.trace.empty(), "correlates by model among multiple active models");
    std::string expected;
    const auto snapshot = gateway.stats();
    for (const auto &row : snapshot["input"]["requests"])
        if (row["model"] == "combo-a")
            expected = row["id"].get<std::string>();
    require(matched.trace == expected, "correlation names the matching model request");
    require(forward("combo-c").trace.empty(), "unrelated model stays unlinked");
}

void statusMetrics() {
    asio::io_context io;
    Upstream provider(io);
    Gateway gateway(io, deadEndpoint(), settingsWith(), {});
    OutputOutcome outcome;
    int completions = 0;
    auto target = unitTarget(provider.url() + "/v1/chat/completions");
    auto peer = detached(io);
    peer->method = "POST";
    peer->url = "/v1/chat/completions";
    peer->body = R"({"model":"m"})";
    peer->headers = {{"content-type", "application/json"}};
    gateway.forward(peer, target, [&](const OutputOutcome &result) {
        ++completions;
        outcome = result;
    });
    runUntil(io, [&] { return completions == 1; }, "status metrics request");
    require(outcome.status == 200, "upstream answered");
    const auto statuses = gateway.stats()["output"]["http"]["statuses"];
    require(statuses.is_object() && statuses.contains("200") && statuses["200"].get<Tick>() >= 1 &&
                statuses.size() == 1,
            "status counters are keyed by observed code strings");
}

void opencodeProfile() {
    require(opencodeFree("https://opencode.ai/zen/v1", true), "opencode.ai without a key is the free profile");
    require(!opencodeFree("https://opencode.ai/zen/v1", false), "a keyed fleet is not the free profile");
    require(!opencodeFree("https://api.example.com/v1", true), "another host is not the free profile");
    require(opencodeBaseUrl("https://opencode.ai/zen/v1") == "https://opencode.ai/inference/v1",
            "the V1 Zen path is rewritten to the V2 inference path");
    require(opencodeBaseUrl("https://opencode.ai/inference/v1/") == "https://opencode.ai/inference/v1",
            "an already V2 base URL is kept");
    const auto session = opencodeSession("member-1");
    require(session.size() == 4 + 12 + 14 && session.starts_with("ses_"), "session id has the OpenCode shape");
    for (std::size_t i = 4; i < 16; ++i)
        require(std::isxdigit(static_cast<unsigned char>(session[i])), "session prefix is hex");
    for (std::size_t i = 16; i < session.size(); ++i)
        require(std::isalnum(static_cast<unsigned char>(session[i])), "session suffix is base62");
    require(opencodeSession("member-1") == session && opencodeSession("member-2") != session,
            "session ids are stable per member and distinct across members");
    require(opencodeUserAgent("opencode/1.18.31") == "opencode/latest/2.0.26/cli",
            "a V1 user agent is replaced by the V2 CLI user agent");
    require(opencodeUserAgent("opencode/latest/2.0.26/cli") == "opencode/latest/2.0.26/cli",
            "a V2 user agent is kept");

    const auto probe = opencodeBody(R"({"model":"deepseek-v4.1-flash-free","max_tokens":8,"stream":false,"messages":[{"role":"user","content":"ping"}]})");
    const J parsed = J::parse(probe);
    require(parsed["stream"] == true && parsed["store"] == false, "the body is forced to stream without storage");
    require(parsed["tool_choice"] == "auto", "tool_choice defaults to auto");
    std::map<std::string, const J *> builtins;
    for (const auto &tool : parsed["tools"])
        builtins[tool["function"]["name"].get<std::string>()] = &tool;
    for (const auto &name : {"edit", "glob", "grep", "read", "shell"})
        require(builtins.contains(name), "every built-in tool is present");
    require(builtins["shell"]->at("function").at("parameters").at("required") == J::array({"command"}),
            "the built-in tool carries its real schema");
    require(builtins["read"]->at("function").at("description").get<std::string>().size() > 100,
            "the built-in tool carries its real description");
    require(parsed["messages"][0]["role"] == "system" &&
                parsed["messages"][0]["content"].get<std::string>().find("<env>") != std::string::npos &&
                parsed["messages"][0]["content"].get<std::string>().find("Working directory:") != std::string::npos &&
                parsed["messages"][0]["content"].get<std::string>().find("</env>") != std::string::npos,
            "a system message carries the <env> block");
    require(parsed["messages"][0]["content"].get<std::string>().find("placeholders that do nothing") != std::string::npos,
            "the placeholder note names the added tools");
    require(parsed["messages"].size() == 2 && parsed["messages"][1]["role"] == "user", "the user message is kept");

    const auto ready = opencodeBody(R"({"model":"m","stream":true,"store":false,"messages":[{"role":"system","content":"<env>\n  Working directory: /work\n</env>"},{"role":"user","content":"hi"}],"tools":[{"type":"function","function":{"name":"bash","description":"","parameters":{"type":"object","properties":{}}}},{"type":"function","function":{"name":"read","description":"","parameters":{"type":"object","properties":{}}}}]})");
    const J kept = J::parse(ready);
    require(kept["messages"].size() == 2 && kept["messages"][0]["content"].get<std::string>().find("<env>") != std::string::npos,
            "an existing env block is not duplicated");
    require(kept["messages"][0]["content"].get<std::string>().find("placeholders that do nothing") != std::string::npos,
            "the placeholder note is still added to an existing system message");
    std::set<std::string> names;
    for (const auto &tool : kept["tools"])
        names.insert(tool["function"]["name"].get<std::string>());
    require(names.contains("bash") && names.contains("read_client") && names.contains("edit") && names.contains("shell"),
            "a whitelisted tool with a foreign schema is renamed and the built-ins are added");
    require(opencodeBody("not json") == "not json", "a non-JSON body is left alone");
}

// Fresh session ids per probe attempt and the bounded session-rotation retry on 429.
void opencodeProbeRetry() {
    std::set<std::string> ids;
    for (int i = 0; i < 100; ++i) {
        const auto id = opencodeSessionId();
        require(id.size() == 4 + 12 + 14 && id.starts_with("ses_"), "fresh session id shape");
        for (std::size_t j = 4; j < 16; ++j)
            require(std::isxdigit(static_cast<unsigned char>(id[j])), "fresh session prefix is hex");
        for (std::size_t j = 16; j < id.size(); ++j)
            require(std::isalnum(static_cast<unsigned char>(id[j])), "fresh session suffix is base62");
        require(ids.insert(id).second, "fresh session ids are unique");
    }
    std::mutex sessionMutex;
    std::set<std::string> threaded;
    std::vector<std::thread> workers;
    for (int t = 0; t < 4; ++t)
        workers.emplace_back([&] {
            for (int i = 0; i < 50; ++i) {
                const auto id = opencodeSessionId();
                std::lock_guard lock(sessionMutex);
                require(threaded.insert(id).second, "session ids stay unique across threads");
            }
        });
    for (auto &worker : workers)
        worker.join();

    Headers headers = opencodeHeaders("", "opencode/latest/2.0.26/cli");
    require(opencodeFreshSession(headers), "session headers are replaced");
    const auto first = header(headers, "x-opencode-session");
    require(first.starts_with("ses_") && header(headers, "x-opencode-session-id") == first &&
                header(headers, "x-session-affinity") == first && header(headers, "x-session-id") == first,
            "all session headers carry the fresh id");
    require(opencodeFreshSession(headers) && header(headers, "x-opencode-session") != first,
            "each replacement mints a new session id");
    Headers plain = {{"User-Agent", "x"}};
    require(!opencodeFreshSession(plain), "headers without session keys are left alone");

    std::vector<Headers> sent;
    int calls = 0;
    const auto result = opencodeProbe("opencode/latest/2.0.26/cli", [&](const Headers &h) {
        sent.push_back(h);
        ++calls;
        Result r;
        if (calls == 1) {
            r.status = 429;
            r.retryAfterMs = 5000;
        } else {
            r.status = 200;
        }
        return r;
    });
    require(result.status == 200 && calls == 2, "a 429 is retried once with a fresh session");
    require(sent.size() == 2 && header(sent[0], "x-opencode-session") != header(sent[1], "x-opencode-session"),
            "the retry uses a new session id");
    require(header(sent[0], "authorization") == "Bearer public" &&
                header(sent[0], "x-opencode-client") == "cli" &&
                header(sent[0], "x-opencode-project") == "global" &&
                header(sent[0], "accept") == "text/event-stream" &&
                header(sent[0], "user-agent") == "opencode/latest/2.0.26/cli",
            "probe headers match the OpenCode CLI shape");

    calls = 0;
    const auto limited = opencodeProbe("opencode/latest/2.0.26/cli", [&](const Headers &) {
        ++calls;
        Result r;
        r.status = 429;
        r.retryAfterMs = calls == 1 ? 5000 : 2000;
        return r;
    });
    require(limited.status == 429 && calls == 2 && limited.retryAfterMs == 5000,
            "a persistent 429 keeps the longest Retry-After");

    calls = 0;
    const auto failed = opencodeProbe("opencode/latest/2.0.26/cli", [&](const Headers &) {
        ++calls;
        Result r;
        r.status = 500;
        return r;
    });
    require(failed.status == 500 && calls == 1, "a non-429 answer is not retried");
}

// --- OpenCode transport fixtures: loopback only, no public network ---

bool requestComplete(const std::string &request) {
    const auto end = request.find("\r\n\r\n");
    if (end == std::string::npos)
        return false;
    std::size_t length = 0;
    std::istringstream in(request.substr(0, end));
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (const auto p = line.find(':'); p != std::string::npos && lower(trim(line.substr(0, p))) == "content-length")
            length = std::size_t(std::strtoull(trim(line.substr(p + 1)).c_str(), nullptr, 10));
    }
    return request.size() >= end + 4 + length;
}

std::string httpReply(int status, const std::string &body, const std::string &extra = "") {
    return "HTTP/1.1 " + std::to_string(status) + " X\r\nContent-Type: application/json\r\n" + extra +
           "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}

std::string chunkedReply(const std::string &body, const std::string &type = "text/event-stream") {
    char size[24];
    const auto end = std::to_chars(size, size + sizeof(size), body.size(), 16).ptr;
    return "HTTP/1.1 200 OK\r\nContent-Type: " + type + "\r\nTransfer-Encoding: chunked\r\n\r\n" +
           std::string(size, end) + "\r\n" + body + "\r\n0\r\n\r\n";
}

struct Pipe : std::enable_shared_from_this<Pipe> {
    tcp::socket a, b;
    Pipe(tcp::socket x, tcp::socket y) : a(std::move(x)), b(std::move(y)) {}
    void start() {
        pump(a, b);
        pump(b, a);
    }
    void pump(tcp::socket &from, tcp::socket &to) {
        auto buf = std::make_shared<std::array<char, 8192>>();
        from.async_read_some(asio::buffer(*buf), [self = shared_from_this(), &from, &to, buf](auto ec, std::size_t n) {
            if (ec)
                return self->close();
            auto data = std::make_shared<std::string>(buf->data(), n);
            asio::async_write(to, asio::buffer(*data), [self, &from, &to, data](auto ec, std::size_t) {
                if (ec)
                    return self->close();
                self->pump(from, to);
            });
        });
    }
    void close() {
        asio::error_code ignored;
        a.close(ignored);
        b.close(ignored);
    }
};

// A loopback CONNECT relay: records the CONNECT head, optionally delays, then pipes to the target.
struct ConnectRelay {
    tcp::acceptor acceptor;
    std::vector<std::string> requests;
    std::string failResponse;
    int delayMs = 0;
    explicit ConnectRelay(asio::io_context &io, std::string fail = {}, int delay = 0)
        : acceptor(io, {tcp::v4(), 0}), failResponse(std::move(fail)), delayMs(delay) {
        accept();
    }
    int port() const { return acceptor.local_endpoint().port(); }
    std::string url() const { return "http://lease:secret@127.0.0.1:" + std::to_string(port()); }
    void accept() {
        acceptor.async_accept([this](auto ec, tcp::socket socket) {
            if (ec)
                return;
            auto s = std::make_shared<tcp::socket>(std::move(socket));
            auto req = std::make_shared<std::string>();
            read(s, req);
            accept();
        });
    }
    void read(std::shared_ptr<tcp::socket> s, std::shared_ptr<std::string> req) {
        auto buf = std::make_shared<std::array<char, 2048>>();
        s->async_read_some(asio::buffer(*buf), [this, s, req, buf](auto ec, std::size_t n) {
            if (ec)
                return;
            req->append(buf->data(), n);
            const auto end = req->find("\r\n\r\n");
            if (end == std::string::npos)
                return read(s, req);
            requests.push_back(req->substr(0, end + 4));
            if (!failResponse.empty()) {
                auto out = std::make_shared<std::string>(failResponse);
                asio::async_write(*s, asio::buffer(*out), [s, out](auto, std::size_t) {
                    asio::error_code ignored;
                    s->shutdown(tcp::socket::shutdown_both, ignored);
                    s->close(ignored);
                });
                return;
            }
            std::istringstream line(req->substr(0, req->find("\r\n")));
            std::string method, authority;
            line >> method >> authority;
            const auto colon = authority.rfind(':');
            const auto host = authority.substr(0, colon);
            const auto port = authority.substr(colon + 1);
            auto upstream = std::make_shared<tcp::socket>(acceptor.get_executor());
            auto timer = std::make_shared<asio::steady_timer>(acceptor.get_executor());
            timer->expires_after(std::chrono::milliseconds(delayMs));
            timer->async_wait([s, req, upstream, timer, host, port](auto ec) {
                if (ec)
                    return;
                asio::error_code ignored;
                const auto address = asio::ip::make_address(host, ignored);
                if (ignored)
                    return;
                upstream->async_connect({address, static_cast<unsigned short>(std::atoi(port.c_str()))},
                                        [s, req, upstream, timer](auto ec) {
                                            if (ec)
                                                return;
                                            auto established = std::make_shared<std::string>(
                                                "HTTP/1.1 200 Connection Established\r\n\r\n");
                                            asio::async_write(*s, asio::buffer(*established),
                                                              [s, req, upstream, established](auto ec, std::size_t) {
                                                                  if (ec)
                                                                      return;
                                                                  auto pipe =
                                                                      std::make_shared<Pipe>(std::move(*s), std::move(*upstream));
                                                                  pipe->start();
                                                                  const auto tail = req->substr(req->find("\r\n\r\n") + 4);
                                                                  if (!tail.empty()) {
                                                                      auto data = std::make_shared<std::string>(tail);
                                                                      asio::async_write(pipe->b, asio::buffer(*data),
                                                                                        [pipe, data](auto, std::size_t) {});
                                                                  }
                                                              });
                                        });
            });
        });
    }
};

// A loopback SOCKS5 relay supporting no-auth and user/password authentication.
struct Socks5Relay {
    tcp::acceptor acceptor;
    std::string user, pass;
    bool reject = false;
    explicit Socks5Relay(asio::io_context &io, std::string u = {}, std::string p = {}, bool refuse = false)
        : acceptor(io, {tcp::v4(), 0}), user(std::move(u)), pass(std::move(p)), reject(refuse) {
        accept();
    }
    int port() const { return acceptor.local_endpoint().port(); }
    std::string url() const {
        return "socks5://" + (user.empty() ? "" : user + ":" + pass + "@") + "127.0.0.1:" + std::to_string(port());
    }
    void accept() {
        acceptor.async_accept([this](auto ec, tcp::socket socket) {
            if (ec)
                return;
            auto s = std::make_shared<tcp::socket>(std::move(socket));
            auto buf = std::make_shared<std::string>();
            read(s, buf, 2, [this, s, buf] { greeting(s, buf); });
            accept();
        });
    }
    template <typename F>
    void read(std::shared_ptr<tcp::socket> s, std::shared_ptr<std::string> buf, std::size_t n, F next) {
        auto chunk = std::make_shared<std::array<char, 512>>();
        asio::async_read(*s, asio::buffer(chunk->data(), n),
                         [s, buf, chunk, n, next = std::move(next)](auto ec, std::size_t) {
                             if (ec)
                                 return;
                             buf->append(chunk->data(), n);
                             next();
                         });
    }
    void greeting(std::shared_ptr<tcp::socket> s, std::shared_ptr<std::string> buf) {
        const std::size_t n = static_cast<unsigned char>((*buf)[1]);
        read(s, buf, n, [this, s, buf] {
            const bool auth = !user.empty();
            auto out = std::make_shared<std::string>(std::string("\x05", 1) + char(reject ? 0xff : auth ? 2 : 0));
            asio::async_write(*s, asio::buffer(*out), [this, s, out, auth](auto ec, std::size_t) {
                if (ec || reject)
                    return;
                if (auth)
                    authStep(s, std::make_shared<std::string>());
                else
                    connectStep(s, std::make_shared<std::string>());
            });
        });
    }
    void authStep(std::shared_ptr<tcp::socket> s, std::shared_ptr<std::string> buf) {
        read(s, buf, 2, [this, s, buf] {
            const std::size_t ulen = static_cast<unsigned char>((*buf)[1]);
            read(s, buf, ulen + 1, [this, s, buf, ulen] {
                const std::size_t plen = static_cast<unsigned char>((*buf)[2 + ulen]);
                read(s, buf, plen, [this, s, buf, ulen, plen] {
                    const std::string u(buf->data() + 2, ulen);
                    const std::string p(buf->data() + 3 + ulen, plen);
                    const bool ok = u == user && p == pass;
                    auto out = std::make_shared<std::string>(std::string("\x01", 1) + char(ok ? 0 : 1));
                    asio::async_write(*s, asio::buffer(*out), [this, s, out, ok](auto ec, std::size_t) {
                        if (ec || !ok)
                            return;
                        connectStep(s, std::make_shared<std::string>());
                    });
                });
            });
        });
    }
    void connectStep(std::shared_ptr<tcp::socket> s, std::shared_ptr<std::string> buf) {
        read(s, buf, 4, [this, s, buf] {
            const auto atyp = static_cast<unsigned char>((*buf)[3]);
            if (atyp == 3) {
                read(s, buf, 1, [this, s, buf] {
                    const std::size_t len = static_cast<unsigned char>((*buf)[4]);
                    read(s, buf, len + 2, [this, s, buf, len] {
                        const std::string host(buf->data() + 5, len);
                        const auto port = (static_cast<unsigned char>((*buf)[5 + len]) << 8) |
                                          static_cast<unsigned char>((*buf)[6 + len]);
                        dial(s, host, port);
                    });
                });
            } else if (atyp == 1) {
                read(s, buf, 6, [this, s, buf] {
                    const auto *p = reinterpret_cast<const unsigned char *>(buf->data() + 4);
                    const std::string host = std::to_string(p[0]) + "." + std::to_string(p[1]) + "." +
                                             std::to_string(p[2]) + "." + std::to_string(p[3]);
                    dial(s, host, (p[4] << 8) | p[5]);
                });
            }
        });
    }
    void dial(std::shared_ptr<tcp::socket> s, const std::string &host, int port) {
        asio::error_code ignored;
        const auto address = asio::ip::make_address(host, ignored);
        if (ignored)
            return;
        auto upstream = std::make_shared<tcp::socket>(acceptor.get_executor());
        upstream->async_connect({address, static_cast<unsigned short>(port)}, [s, upstream](auto ec) {
            if (ec)
                return;
            auto out = std::make_shared<std::string>(std::string("\x05\x00\x00\x01\x00\x00\x00\x00\x00\x00", 10));
            asio::async_write(*s, asio::buffer(*out), [s, upstream, out](auto ec, std::size_t) {
                if (ec)
                    return;
                auto pipe = std::make_shared<Pipe>(std::move(*s), std::move(*upstream));
                pipe->start();
            });
        });
    }
};

struct TestCert {
    std::string certPath, keyPath;
    ~TestCert() {
        std::error_code ignored;
        std::filesystem::remove(certPath, ignored);
        std::filesystem::remove(keyPath, ignored);
    }
};

TestCert makeTestCert() {
    EVP_PKEY *pkey = EVP_RSA_gen(2048);
    require(pkey != nullptr, "test key");
    X509 *cert = X509_new();
    require(cert != nullptr, "test cert");
    X509_set_version(cert, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(cert), 1);
    X509_gmtime_adj(X509_get_notBefore(cert), -3600);
    X509_gmtime_adj(X509_get_notAfter(cert), 60L * 60 * 24 * 365 * 50);
    X509_set_pubkey(cert, pkey);
    X509_NAME *name = X509_get_subject_name(cert);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char *>("localhost"), -1, -1,
                               0);
    X509_set_issuer_name(cert, name);
    X509V3_CTX v3;
    X509V3_set_ctx_nodb(&v3);
    X509V3_set_ctx(&v3, cert, cert, nullptr, nullptr, 0);
    auto addExt = [&](int nid, const char *value) {
        X509_EXTENSION *ext = X509V3_EXT_conf_nid(nullptr, &v3, nid, value);
        require(ext != nullptr, "test cert extension");
        X509_add_ext(cert, ext, -1);
        X509_EXTENSION_free(ext);
    };
    addExt(NID_basic_constraints, "critical,CA:TRUE");
    addExt(NID_subject_alt_name, "DNS:localhost,IP:127.0.0.1");
    require(X509_sign(cert, pkey, EVP_sha256()) > 0, "test cert sign");
    const auto base = (std::filesystem::temp_directory_path() / ("anydrip-unit-" + uid())).string();
    TestCert result{base + ".pem", base + ".key"};
    {
        FILE *f = std::fopen(result.certPath.c_str(), "wb");
        require(f != nullptr, "test cert file");
        PEM_write_X509(f, cert);
        std::fclose(f);
    }
    {
        FILE *f = std::fopen(result.keyPath.c_str(), "wb");
        require(f != nullptr, "test key file");
        PEM_write_PrivateKey(f, pkey, nullptr, nullptr, 0, nullptr, nullptr);
        std::fclose(f);
    }
    X509_free(cert);
    EVP_PKEY_free(pkey);
    return result;
}

// A loopback TLS origin using the test certificate; records each request and answers with a
// scripted response (the last one repeats).
struct TlsOrigin {
    struct Reply {
        std::string data;
        bool closeWithoutNotify = false;
        int delayMs = 0;
    };
    asio::ssl::context ctx;
    tcp::acceptor acceptor;
    std::vector<std::string> requests;
    std::vector<Reply> replies;
    int hits = 0;
    TlsOrigin(asio::io_context &io, const std::string &certPath, const std::string &keyPath,
              std::vector<Reply> script = {})
        : ctx(asio::ssl::context::tls_server), acceptor(io, {tcp::v4(), 0}), replies(std::move(script)) {
        ctx.use_certificate_chain_file(certPath);
        ctx.use_private_key_file(keyPath, asio::ssl::context::pem);
        accept();
    }
    int port() const { return acceptor.local_endpoint().port(); }
    std::string url(const std::string &path = "/v1/chat/completions") const {
        return "https://127.0.0.1:" + std::to_string(port()) + path;
    }
    void accept() {
        acceptor.async_accept([this](auto ec, tcp::socket socket) {
            if (ec)
                return;
            ++hits;
            auto stream = std::make_shared<asio::ssl::stream<tcp::socket>>(std::move(socket), ctx);
            stream->async_handshake(asio::ssl::stream_base::server, [this, stream](auto ec) {
                if (ec)
                    return;
                read(stream, std::make_shared<std::string>());
            });
            accept();
        });
    }
    void read(std::shared_ptr<asio::ssl::stream<tcp::socket>> stream, std::shared_ptr<std::string> req) {
        auto buf = std::make_shared<std::array<char, 4096>>();
        stream->async_read_some(asio::buffer(*buf), [this, stream, req, buf](auto ec, std::size_t n) {
            if (ec)
                return;
            req->append(buf->data(), n);
            if (!requestComplete(*req))
                return read(stream, req);
            requests.push_back(*req);
            Reply reply = replies.empty() ? Reply{httpReply(200, R"({"ok":true})")}
                                          : replies.size() > 1 ? replies.front() : replies.back();
            if (replies.size() > 1)
                replies.erase(replies.begin());
            auto out = std::make_shared<std::string>(reply.data);
            auto send = [stream, out, reply] {
                asio::async_write(*stream, asio::buffer(*out), [stream, out, reply](auto ec, std::size_t) {
                    if (ec)
                        return;
                    if (reply.closeWithoutNotify) {
                        asio::error_code ignored;
                        stream->next_layer().shutdown(tcp::socket::shutdown_both, ignored);
                        stream->next_layer().close(ignored);
                    } else {
                        stream->async_shutdown([stream](auto) {});
                    }
                });
            };
            if (reply.delayMs > 0) {
                auto timer = std::make_shared<asio::steady_timer>(acceptor.get_executor());
                timer->expires_after(std::chrono::milliseconds(reply.delayMs));
                timer->async_wait([send, timer](auto ec) {
                    if (!ec)
                        send();
                });
            } else {
                send();
            }
        });
    }
};

// Runs a loopback io_context on a background thread for blocking opencodeFetch calls.
struct IoRunner {
    asio::io_context io;
    asio::executor_work_guard<asio::io_context::executor_type> work{asio::make_work_guard(io)};
    std::thread thread{[this] { io.run(); }};
    void sync() {
        std::promise<void> done;
        asio::post(io, [&done] { done.set_value(); });
        done.get_future().wait();
    }
    ~IoRunner() {
        work.reset();
        io.stop();
        thread.join();
    }
};

std::unique_ptr<TlsOrigin> tlsOrigin(asio::io_context &io, const TestCert &cert,
                                     std::vector<TlsOrigin::Reply> script = {}) {
    return std::make_unique<TlsOrigin>(io, cert.certPath, cert.keyPath, std::move(script));
}

void curlShareTls() {
    const auto cert = makeTestCert();
    asio::io_context io;
    auto origin = tlsOrigin(io, cert);
    CurlLoop loop(io);
    require(loop.share() != nullptr, "curl loop exposes a shared DNS/TLS cache");
    require(curl_share_setopt(loop.share(), CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION) == CURLSHE_OK,
            "curl share accepts the SSL session cache option");
    auto fetch = [&] {
        CURL *easy = curl_easy_init();
        require(easy != nullptr, "easy init");
        curl_easy_setopt(easy, CURLOPT_SHARE, loop.share());
        curl_easy_setopt(easy, CURLOPT_URL, origin->url().c_str());
        curl_easy_setopt(easy, CURLOPT_CAINFO, cert.certPath.c_str());
        curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(easy, CURLOPT_TIMEOUT_MS, 5000L);
        curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION,
                         +[](char *, std::size_t size, std::size_t n, void *) -> std::size_t { return size * n; });
        bool finished = false;
        CURLcode result = CURLE_FAILED_INIT;
        require(loop.add(easy, [&](CURLcode code) {
            result = code;
            finished = true;
        }), "add easy");
        runUntil(io, [&] { return finished; }, "shared TLS request");
        loop.remove(easy);
        curl_easy_cleanup(easy);
        return result;
    };
    require(fetch() == CURLE_OK, "first TLS request");
    require(fetch() == CURLE_OK, "second TLS request");
    require(origin->requests.size() == 2 && origin->hits == 2, "both TLS requests reached the origin");
}

// The probe transport for opencode.ai: its own TLS ClientHello, V2 request shape and proxy
// support. The relay itself is transparent and never shapes a request for opencode.
void opencodeTransport() {
    const auto cert = makeTestCert();
#ifdef _WIN32
    _putenv_s("SSL_CERT_FILE", cert.certPath.c_str());
#else
    setenv("SSL_CERT_FILE", cert.certPath.c_str(), 1);
#endif
    const std::string body = R"({"model":"m","messages":[{"role":"user","content":"hi"}]})";
    const auto payload = opencodeBody(body);
    const auto session = opencodeSession("member-open");
    const std::vector<std::pair<std::string, std::string>> headers = {
        {"Authorization", "Bearer public"},
        {"x-opencode-client", "cli"},
        {"x-opencode-project", "global"},
        {"x-opencode-session", session},
        {"x-opencode-session-id", session},
        {"x-session-affinity", session},
        {"x-session-id", session},
        {"Accept", "text/event-stream"},
        {"User-Agent", opencodeUserAgent("opencode/1.18.31")}};

    // Direct HTTPS: the dedicated transport completes the handshake, sends the V2 request and
    // returns the streamed answer.
    {
        IoRunner runner;
        auto origin = tlsOrigin(runner.io, cert, {TlsOrigin::Reply{chunkedReply("data: {\"choices\":[]}\n\n")}});
        const auto result = opencodeFetch(origin->url(), 5000, "", "POST", payload, headers);
        runner.sync();
        require(result.status == 200 && result.error.empty(), "opencodeFetch serves a direct HTTPS origin");
        require(origin->requests.size() == 1, "one upstream request");
        const auto &sent = origin->requests[0];
        require(sent.starts_with("POST /v1/chat/completions HTTP/1.1\r\n"), "request line");
        require(sent.find("Authorization: Bearer public\r\n") != std::string::npos, "public bearer credential");
        require(sent.find("x-opencode-client: cli\r\n") != std::string::npos, "opencode client header");
        require(sent.find("x-opencode-session: ses_") != std::string::npos, "opencode session header");
        require(sent.find("Accept: text/event-stream\r\n") != std::string::npos, "opencode accept header");
        require(sent.find("Content-Type: application/json\r\n") != std::string::npos, "opencode content type");
        require(sent.find("User-Agent: opencode/latest/2.0.26/cli\r\n") != std::string::npos, "opencode user agent");
        require(sent.find("Bearer incoming") == std::string::npos, "client credential is not forwarded");
        const auto sentBody = sent.substr(sent.find("\r\n\r\n") + 4);
        const J parsed = J::parse(sentBody);
        require(parsed["stream"] == true && parsed["store"] == false, "opencode body forces stream without storage");
        require(parsed["tools"].size() >= 5, "opencode body carries the built-in tools");
        require(parsed["messages"][0]["content"].get<std::string>().find("<env>") != std::string::npos,
                "opencode body carries the env block");
        require(result.data.find("data: {\"choices\":[]}") != std::string::npos, "the streamed answer is returned");
    }

    // 1xx responses are skipped; content-length bodies complete without waiting for EOF.
    {
        IoRunner runner;
        auto origin = tlsOrigin(runner.io, cert,
                                {TlsOrigin::Reply{"HTTP/1.1 100 Continue\r\n\r\n" + httpReply(200, R"({"ok":true})")}});
        const auto result = opencodeFetch(origin->url(), 5000, "", "POST", payload, headers);
        require(result.status == 200 && result.data.find(R"({"ok":true})") != std::string::npos,
                "a 1xx response is skipped and the final content-length answer is returned");
    }

    // An EOF-delimited response completes when the origin closes the TLS connection cleanly.
    {
        IoRunner runner;
        auto origin = tlsOrigin(runner.io, cert, {TlsOrigin::Reply{
            "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\ndata: hi\n\n"}});
        const auto result = opencodeFetch(origin->url(), 5000, "", "POST", payload, headers);
        require(result.status == 200 && result.error.empty() && result.data.find("data: hi") != std::string::npos,
                "an EOF-delimited response completes cleanly");
    }

    // Proxy CONNECT: the transport sends the proxy credential and tunnels the exchange.
    {
        IoRunner runner;
        auto origin = tlsOrigin(runner.io, cert);
        ConnectRelay relay(runner.io);
        const auto result = opencodeFetch(origin->url(), 5000, relay.url(), "POST", payload, headers);
        runner.sync();
        require(result.status == 200 && result.error.empty(), "opencodeFetch serves through a CONNECT proxy");
        require(relay.requests.size() == 1 &&
                    relay.requests[0].starts_with("CONNECT 127.0.0.1:" + std::to_string(origin->port()) +
                                                  " HTTP/1.1\r\n") &&
                    relay.requests[0].find("Proxy-Authorization: Basic bGVhc2U6c2VjcmV0\r\n") != std::string::npos,
                "the CONNECT request names the origin and carries the proxy credential");
        require(origin->requests.size() == 1 && result.data.find(R"({"ok":true})") != std::string::npos,
                "the tunnel carries the request and the answer");
    }

    // Proxy CONNECT failures: any non-200 status (including a redirect) fails the transport.
    for (const auto *status : {"502 Bad Gateway", "407 Proxy Authentication Required", "302 Found"}) {
        IoRunner runner;
        auto origin = tlsOrigin(runner.io, cert);
        ConnectRelay relay(runner.io, std::string("HTTP/1.1 ") + status + "\r\nContent-Length: 0\r\n\r\n");
        const auto result = opencodeFetch(origin->url(), 5000, relay.url(), "POST", payload, headers);
        runner.sync();
        require(result.status != 200 && !result.error.empty() && origin->requests.empty(),
                std::string("a non-200 CONNECT (") + status + ") fails the transport");
    }

    // SOCKS5: no-auth and user/password handshakes, plus a rejected handshake.
    {
        IoRunner runner;
        auto origin = tlsOrigin(runner.io, cert);
        Socks5Relay socks(runner.io);
        const auto result = opencodeFetch(origin->url(), 5000, socks.url(), "POST", payload, headers);
        runner.sync();
        require(result.status == 200 && result.error.empty() && origin->requests.size() == 1,
                "a SOCKS5 no-auth proxy serves the transport");
    }
    {
        IoRunner runner;
        auto origin = tlsOrigin(runner.io, cert);
        Socks5Relay socks(runner.io, "user", "pass");
        const auto result = opencodeFetch(origin->url(), 5000, socks.url(), "POST", payload, headers);
        runner.sync();
        require(result.status == 200 && result.error.empty() && origin->requests.size() == 1,
                "a SOCKS5 user/password proxy serves the transport");
    }
    {
        IoRunner runner;
        auto origin = tlsOrigin(runner.io, cert);
        Socks5Relay socks(runner.io, "user", "pass");
        const auto result = opencodeFetch(origin->url(), 5000,
                                          "socks5://user:wrong@127.0.0.1:" + std::to_string(socks.port()),
                                          "POST", payload, headers);
        runner.sync();
        require(result.status != 200 && result.error == "proxy" && origin->requests.empty(),
                "a rejected SOCKS5 handshake is a proxy failure");
    }

    // A slow tunnel setup still leaves time for the origin TLS handshake.
    {
        IoRunner runner;
        auto origin = tlsOrigin(runner.io, cert);
        ConnectRelay slow(runner.io, {}, 150);
        const auto result = opencodeFetch(origin->url(), 5000, slow.url(), "POST", payload, headers);
        runner.sync();
        require(result.status == 200 && result.error.empty() && origin->requests.size() == 1,
                "a slow tunnel setup still completes the exchange");
    }
}

} // namespace

int main() {
    using namespace anydrip;
    try {
        require(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK, "curl init");
        inspection();
        settingsBounds();
        queuedCancellation();
        preadmission();
        boundedAdmission();
        reservationModes();
        reservationReleasedAtCommit();
        connectionSlotReleasedOnClose();
        runningDestruction();
        loopbackChain();
        candidateFailover();
        committedStreamIsNeverReplayed();
        slowHeadFailover();
        truncatedHeadFailover();
        emptyBodyResponsesCommit();
        totalBudgetAcrossCandidates();
        rejectDeliversOutcome();
        refusalFailover();
        retryWait();
        inferredCorrelation();
        breakerTrips();
        priorityAndShedding();
        breakerHalfOpen();
        retryAfterCircuit();
        eventFraming();
        headerCase();
        clientCoalescing();
        exchangeReuse();
        limitsRefresh();
        inferredCorrelationByModel();
        statusMetrics();
        opencodeProfile();
        opencodeProbeRetry();
        opencodeTransport();
        curlShareTls();
    } catch (const std::exception &e) {
        std::cerr << "unit failed: " << e.what() << '\n';
        return 1;
    }
    std::cout << "unit passed\n";
}
