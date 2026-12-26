#include "anydrip/core/metrics.hpp"
#include "anydrip/core/settings.hpp"
#include "anydrip/gateway/gateway.hpp"
#include "anydrip/gateway/guard.hpp"
#include "anydrip/gateway/limits.hpp"
#include "anydrip/network/proxy_relay.hpp"
#include "anydrip/network/tunnel_config.hpp"
#include "anydrip/proxy/endpoint.hpp"
#include <asio.hpp>
#include <curl/curl.h>
#include <iostream>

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
            pending["input"]["latency"].is_null());
    require(gateway.cancel(pending["input"]["requests"][0]["id"].get<std::string>()));
    runUntil(io, [&] { return gateway.stats()["input"]["queued"] == 0; }, "queued cancellation");
    stats = gateway.stats();
    const auto &totals = stats["input"]["totals"];
    require(totals["received"] == 1 && totals["accepted"] == 1 && totals["cancelled"] == 1 && totals["failed"] == 1);
    require(stats["router"]["totals"]["attempts"] == 0 && stats["input"]["latency"]["count"] == 1 &&
                stats["router"]["latency"].is_null() && stats["input"]["reservedBytes"] == 0 &&
                stats["input"]["oldestQueuedMs"] == 0,
            "Queued cancellation must release its reservation and record only ingress duration");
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

    runUntil(io, [&] { return !gateway.stats()["series"]["points"].empty(); }, "series point", 3000);
    const auto series = gateway.stats()["series"];
    const auto point = series["points"][0];
    require(series["stepSec"] == 1 && point["usable"] == 3 && point["inRps"].get<double>() > 0 &&
            point["outRps"].get<double>() > 0 && point.contains("p95Ms") && point.contains("queued") &&
            point.contains("active") && point.contains("errors") && point["t"].get<Tick>() > 0);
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
    Gateway gateway(io, deadEndpoint(), settingsWith(), {});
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
        runningDestruction();
        loopbackChain();
        candidateFailover();
        committedStreamIsNeverReplayed();
        inferredCorrelation();
    } catch (const std::exception &e) {
        std::cerr << "unit failed: " << e.what() << '\n';
        return 1;
    }
    std::cout << "unit passed\n";
}
