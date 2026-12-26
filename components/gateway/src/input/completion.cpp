#include "relay.hpp"
#include "../codes.hpp"
#include "anydrip/network/errors.hpp"

namespace anydrip {
namespace {
// The status a client gets for a failure that 9Router did not express with one itself.
int statusFor(const std::string &error) {
    return error == "auth" ? 401 : error == "denied" ? 403 : error == "quota" ? 429 : error == "timeout" ? 504 : 502;
}
bool denied(int code) { return code == 401 || code == 403; }
} // namespace

void InputRelay::complete(const Ref &r, CURLcode result) {
    const Tick t = now();
    auto error = r->error.empty() ? netError(result) : r->error;
    const bool responseFailure = !r->error.empty() && !r->error.starts_with("http_");
    r->errorSource = r->error == "buffer_limit"                 ? "gateway"
                     : result != CURLE_OK && !responseFailure   ? "router_transport"
                     : error.empty()                            ? ""
                                                                : "router_response";
    if (!r->raw && error.empty()) {
        if (r->sse)
            error = r->events->finish(r->policy.inference);
        else if (!r->client->sent && r->plain && r->code != 204)
            error = validateJson(r->held, r->path);
        else if (!r->client->sent && r->held.empty())
            error = "empty";
    }
    if (r->code >= 500 && r->code < 600 && !r->held.empty()) {
        const auto body = appError(parseBody(r->held));
        if (body == "auth" || body == "denied" || (body == "quota" && r->code != 429))
            error = body;
    }
    if (localError(error))
        r->errorSource = "gateway";
    else if (result == CURLE_OK && !error.empty())
        r->errorSource = "router_response";
    recordAttempt(*r, error, r->code ? r->code : result == CURLE_OPERATION_TIMEDOUT ? 504 : 502);
    if (retry(r, error, result, t))
        return;
    int status = 0;
    if (!error.empty() && (result != CURLE_OK || r->code < 400) && !r->raw)
        status = statusFor(error);
    if (result != CURLE_OK && !status)
        status = 502;
    finish(r, error, status);
}

// Updates the provider circuit and, when it is still safe, sends the same request to 9Router
// again. A request whose bytes already reached the client is never replayed.
bool InputRelay::retry(const Ref &r, const std::string &error, CURLcode, Tick t) {
    auto &circuit = windows[r->circuit];
    Tick delay = retryAfter(header(r->response, "retry-after"));
    if ((r->code == 429 || r->code == 503) && delay && circuit.blocked < t + delay) {
        circuit.blocked = t + delay;
        circuit.blockedStatus = r->code;
    }
    const bool repeatable = retryable(error) && !denied(r->code);
    if (repeatable && r->code != 429 && ++circuit.failures >= cfg.breakerFailures) {
        if (circuit.blocked < t + cfg.breakerPauseMs) {
            circuit.blocked = t + cfg.breakerPauseMs;
            circuit.blockedStatus = 503;
        }
        circuit.failures = 0;
        event(*r, "circuit_open", error);
    } else if (error.empty())
        circuit.failures = 0;
    retryWindow.trimOld(t);
    delay = std::max(delay, cfg.retryDelayMs << (r->tries - 1));
    if (!repeatable || !r->canRetry || r->client->sent || r->cancelled || r->tries > cfg.retries ||
        int(retryWindow.hits.size()) >= cfg.retryPerMinute || std::max(t + delay, circuit.blocked) >= r->deadline)
        return false;
    event(*r, "retry", error);
    ++toRouter.retried;
    ++inbound.retried;
    retryWindow.hits.push_back(t);
    detach(*r);
    r->due = t + delay;
    schedule();
    return true;
}

void InputRelay::finish(const Ref &r, const std::string &error, int status, Tick retryMs) {
    const int observed = r->code >= 100 && r->code <= 599 ? r->code
                         : status                         ? status
                         : error.empty()                  ? 502
                         : error == "timeout"             ? 504
                                                          : 502;
    const int delivered = r->client->sent ? observed : status ? status : observed;
    if (!r->code)
        r->code = observed;
    if (localError(error))
        r->errorSource = "gateway";
    recordAttempt(*r, error, observed);
    event(*r, error.empty() ? "completed" : r->cancelled ? "cancelled" : "failed", error);
    const auto elapsed = now() - r->birth;
    span(*r, "input", "request", elapsed, error);
    detach(*r);
    inbound.record(delivered, error, r->errorSource, elapsed, r->cancelled);
    wiring.step.latency.record(elapsed);
    if (!error.empty() || delivered >= 400)
        ++wiring.step.errors;
    wiring.budget.reserved -= Tick(r->client->body.size() + r->policy.cap);
    const auto keep = r;
    jobs.erase(r->id);
    const auto client = keep->client;
    client->cancel = {};
    schedule();
    wiring.flush->notify(wiring.io);
    if (client->closed)
        return;
    wiring.flush->track(client);
    if (!client->sent && status) {
        if (retryMs > 0)
            client->reply(status,
                          dump(J{{"error", {{"message", error}, {"type", "gateway_error"}}}, {"request_id", keep->id}}),
                          "application/json", "Retry-After: " + std::to_string((retryMs + 999) / 1000) + "\r\n");
        else
            client->fail(status, error, keep->id);
        return;
    }
    keep->commit();
    const bool completeBody = error.empty() || (!status && keep->code >= 400) || (!status && !keep->sse);
    if (completeBody && client->method != "HEAD" && keep->code != 204 && keep->code != 304)
        client->send("0\r\n\r\n");
    client->end();
}
} // namespace anydrip
