#include "relay.hpp"
#include "../codes.hpp"
#include "anydrip/network/errors.hpp"

namespace anydrip {
OutputRelay::OutputRelay(Wiring w, OutputConfig config)
    : wiring(std::move(w)), cfg(config), loop(wiring.io), grace(wiring.io) {}

OutputRelay::~OutputRelay() {
    alive.reset();
    while (!jobs.empty()) {
        const auto r = jobs.begin()->second;
        r->cancelled = true;
        finish(r, "cancelled", 499);
    }
}

void OutputRelay::configure(OutputConfig config) { cfg = config; }

void OutputRelay::route(const std::string &requestId, const std::string &proxy) {
    if (const auto it = jobs.find(requestId); it != jobs.end())
        it->second->routeProxy = proxy;
}

void OutputRelay::beginShutdown() {
    draining = true;
    grace.expires_after(std::chrono::milliseconds(cfg.graceMs));
    grace.async_wait([this, guard = std::weak_ptr<bool>(alive)](auto ec) {
        if (ec || guard.expired())
            return;
        while (!jobs.empty())
            finish(jobs.begin()->second, "deadline", 504);
    });
}

void OutputRelay::complete(const Ref &r, CURLcode result) {
    r->pending = false;
    auto error = r->error.empty() ? netError(result) : r->error;
    const bool responseFailure = !r->error.empty() && !r->error.starts_with("http_");
    r->errorSource = r->error == "buffer_limit"               ? "gateway"
                     : result != CURLE_OK && !responseFailure ? "provider_transport"
                     : error.empty()                          ? ""
                                                              : "provider_response";
    // Read curl's evidence before the handle is released.
    long connectStatus = 0;
    curl_easy_getinfo(r->easy, CURLINFO_HTTP_CONNECTCODE, &connectStatus);
    const auto &candidate = r->candidate();
    const bool shielded = !candidate.transportProxy.empty();
    const bool unreachable = result == CURLE_COULDNT_RESOLVE_PROXY || result == CURLE_PROXY ||
                             result == CURLE_COULDNT_CONNECT;
    // The loopback relay picks among raw routes and tracks their failures itself, so the initially
    // selected proxy is only blamed when this call talked to it directly.
    r->proxyFailure = !shielded && !candidate.proxy.empty() && (unreachable || connectStatus == 407);
    const bool shieldUnavailable = shielded && !r->established && (connectStatus >= 400 || unreachable);
    if (shieldUnavailable)
        r->errorSource = "proxy_transport";
    if (!shieldUnavailable && !responseFailure)
        if (const auto transport = netError(result); !transport.empty())
            error = transport;
    if (const auto wait = retryAfter(header(r->response, "retry-after")); wait > 0)
        r->retryAfterMs = std::min<Tick>(Tick(cfg.retryAfterMaxSec) * 1000, std::max(r->retryAfterMs, wait));
    const auto finalError = shieldUnavailable ? "proxy_unavailable" : error;
    const int finalStatus = shieldUnavailable ? 503
                           : result == CURLE_OK ? 0
                           : result == CURLE_OPERATION_TIMEDOUT ? 504 : 502;
    // A completed HTTP exchange is the provider's own answer, even when it is a refusal; once any
    // byte reached the client nothing may be replayed.
    const bool answered = result == CURLE_OK && r->code >= 100 &&
                          (r->error.empty() || r->error.starts_with("http_"));
    if (answered || r->client->sent || r->cancelled) {
        record(r, finalError, r->code >= 100 ? r->code : finalStatus);
        return finish(r, finalError, finalStatus);
    }
    record(r, finalError, finalStatus);
    ++r->at;
    advance(r, finalError, finalStatus);
}

void OutputRelay::report(const Job &r, const std::string &error, int status, const OutputDone &done) const {
    if (!done)
        return;
    const auto &candidate = r.candidate();
    OutputOutcome outcome;
    outcome.requestId = r.id;
    outcome.fleet = r.target.fleet;
    outcome.provider = r.target.provider;
    outcome.member = candidate.member;
    outcome.proxy = r.usedProxy();
    outcome.error = safeError(error);
    outcome.status = status;
    outcome.cancelled = r.cancelled;
    outcome.committed = r.client->sent;
    outcome.shielded = !candidate.transportProxy.empty();
    outcome.established = r.established;
    outcome.proxyFailure = r.proxyFailure && !localError(error);
    outcome.attempts = int(r.tries.size());
    outcome.tries = r.tries;
    outcome.retryAfterMs = r.retryAfterMs;
    outcome.ms = now() - r.birth;
    outcome.ttfbMs = r.ttfb;
    done(outcome);
}

void OutputRelay::finish(const Ref &r, const std::string &error, int status) {
    if (r->pending) { // cancelled or shut down while an attempt was in flight
        r->pending = false;
        record(r, error, r->code >= 100 ? r->code : status);
    }
    const int observed = r->code >= 100 && r->code <= 599 ? r->code
                         : status                         ? status
                         : error == "timeout"             ? 504
                                                          : 502;
    const int delivered = r->client->sent ? observed : status ? status : observed;
    if (localError(error))
        r->errorSource = "gateway";
    const auto keep = r;
    const auto elapsed = now() - keep->birth;
    metrics.record(delivered, error, keep->errorSource, elapsed, keep->cancelled);
    event(*keep, error.empty() ? "completed" : keep->cancelled ? "cancelled" : "failed", error);
    span(*keep, elapsed, error);
    const auto client = keep->client;
    // The outcome describes the state before this function writes its own error reply.
    const bool committed = client->sent;
    client->drained = {};
    keep->stop(loop);
    wiring.budget.reserved -= Tick(keep->reserved);
    jobs.erase(keep->id);
    client->cancel = {};
    const auto done = std::move(keep->done);
    report(*keep, error, observed, done);
    wiring.flush->notify(wiring.io);
    if (client->closed)
        return;
    wiring.flush->track(client);
    if (!committed && status) {
        const auto retry = keep->retryAfterMs > 0
                               ? "Retry-After: " + std::to_string((keep->retryAfterMs + 999) / 1000) + "\r\n"
                               : "";
        J body = {{"error", {{"message", error}, {"type", "gateway_error"}, {"reasonCode", safeError(error)}}},
                  {"request_id", keep->id}};
        if (!keep->correlation.trace.empty())
            body["trace"] = keep->correlation.trace;
        return client->reply(status, dump(body), "application/json", retry);
    }
    keep->commit();
    if (!status && client->method != "HEAD" && keep->code != 204 && keep->code != 304)
        client->send("0\r\n\r\n");
    client->end();
}

void OutputRelay::reject(Peer client, const OutputTarget &target, const std::string &reason, int status,
                         Tick retryMs, const Correlation &correlation) {
    Job r;
    r.client = std::move(client);
    r.id = target.requestId.empty() ? uid() : target.requestId;
    r.target = target;
    r.correlation = correlation;
    r.errorSource = "gateway";
    r.code = status >= 400 && status <= 599 ? status : 503;
    auto error = safeError(reason);
    if (error.empty())
        error = "unavailable";
    ++metrics.received;
    ++metrics.rejected;
    metrics.rejections.add(error == "overload"
                               ? (jobs.size() >= std::size_t(wiring.limit) ? "active_full" : "memory_full")
                               : error);
    metrics.record(r.code, error, "gateway", now() - r.birth);
    event(r, "rejected", error);
    span(r, now() - r.birth, error);
    if (r.client->closed || r.client->sent)
        return;
    wiring.flush->track(r.client);
    r.client->reply(r.code, dump(J{{"error", {{"message", error}, {"type", "gateway_error"}}}}), "application/json",
                    retryMs > 0 ? "Retry-After: " + std::to_string((retryMs + 999) / 1000) + "\r\n" : "");
}
} // namespace anydrip
