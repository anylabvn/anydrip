#include "relay.hpp"
#include "../codes.hpp"

namespace anydrip {
J InputRelay::row(const Job &r) const {
    const Tick t = now();
    return {{"id", r.id}, {"trace", r.id}, {"stage", r.running || r.tries ? "router" : "ingress"},
            {"errorSource", r.errorSource}, {"harness", r.harness}, {"provider", r.provider},
            {"model", r.model}, {"group", r.group}, {"attempt", r.tries},
            {"state", r.running ? "active" : r.tries ? "retry" : "queued"}, {"status", r.code},
            {"waitMs", (r.firstSent ? r.firstSent : t) - r.birth}, {"totalMs", t - r.birth},
            {"upstreamMs", r.running ? t - r.sentAt : 0}, {"ttfbMs", r.ttfb},
            {"committed", r.client->sent}};
}

void InputRelay::event(const Job &r, const char *phase, const std::string &error) {
    if (!wiring.event)
        return;
    auto entry = row(r);
    entry["event"] = phase;
    entry["error"] = safeError(error);
    if (!error.empty() && (localError(error) || std::string(phase) == "rejected")) {
        entry["stage"] = "ingress";
        entry["errorSource"] = "gateway";
    }
    entry["area"] = "request";
    wiring.event(std::move(entry));
}

void InputRelay::span(const Job &r, const char *hopName, const char *name, Tick ms,
                      const std::string &error) const {
    if (!wiring.span)
        return;
    ms = std::max<Tick>(0, ms);
    wiring.span(Span{r.id, hopName, name, error.empty() ? "ok" : "error", safeError(error), "",
                     r.provider, "", "", epoch() - ms, ms, r.tries}
                    .json());
}

void InputRelay::recordAttempt(Job &r, const std::string &error, int status) {
    if (!r.running || r.attemptCounted)
        return;
    r.attemptCounted = true;
    const auto elapsed = now() - r.sentAt;
    toRouter.record(status, error, r.errorSource, elapsed, r.cancelled);
    span(r, "router", "attempt", elapsed, error);
}

J InputRelay::input(Tick t) {
    Tick oldest = 0;
    J requests = J::array();
    for (const auto &[id, r] : jobs) {
        if (!r->running)
            oldest = std::max(oldest, t - r->birth);
        if (requests.size() < std::size_t(cfg.listed))
            requests.push_back(row(*r));
    }
    return {{"active", active()}, {"queued", queued()}, {"oldestQueuedMs", oldest}, {"paused", paused},
            {"draining", draining},
            {"limits", {{"active", cfg.global.active}, {"queue", cfg.queueSize},
                        {"maxPerSecond", cfg.global.rps}, {"maxPerMinute", cfg.global.rpm},
                        {"minGapMs", cfg.global.gapMs}, {"queueWaitMs", cfg.queueWaitMs},
                        {"deadlineMs", cfg.deadlineMs}, {"memoryBytes", wiring.budget.limit}}},
            {"reservedBytes", wiring.budget.reserved}, {"rate", inbound.rate(t)},
            {"totals", {{"received", inbound.received}, {"accepted", inbound.accepted}, {"ok", inbound.ok},
                        {"failed", inbound.failed - inbound.rejected}, {"rejected", inbound.rejected},
                        {"cancelled", inbound.cancelled}, {"retried", inbound.retried}}},
            {"latency", latencyJson(inbound.latency)}, {"errors", inbound.errors.json()},
            {"rejections", inbound.rejections.json()}, {"requests", std::move(requests)}};
}

J InputRelay::router(Tick t) {
    J circuits = J::array();
    for (const auto &[scope, w] : windows)
        if (w.blocked > t)
            circuits.push_back({{"scope", scope}, {"blockedMs", w.blocked - t}, {"status", w.blockedStatus}});
    return {{"active", active()}, {"limit", cfg.global.active}, {"rate", toRouter.rate(t)},
            {"totals", {{"attempts", toRouter.attempts}, {"ok", toRouter.ok}, {"failed", toRouter.failed},
                        {"cancelled", toRouter.cancelled}, {"retried", toRouter.retried},
                        {"transportErrors", toRouter.transportErrors},
                        {"responseErrors", toRouter.responseErrors}}},
            {"latency", latencyJson(toRouter.latency)}, {"errors", toRouter.errors.json()},
            {"circuits", std::move(circuits)}};
}
} // namespace anydrip
