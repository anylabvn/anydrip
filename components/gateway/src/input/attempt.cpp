#include "relay.hpp"

namespace anydrip {
void InputRelay::addRouterHeaders(Job &r) {
    const auto &headers = r.client->headers;
    const bool passthrough = r.policy.mode == StreamMode::Passthrough;
    const auto drop = hop(headers);
    for (const auto &[name, value] : headers) {
        if (drop.contains(name) || startsWithLower(name, "x-anydrip-") || startsWithLower(name, "x-9r-") ||
            (equalsLower(name, "accept-encoding") && !passthrough))
            continue;
        r.addHeader(name, value);
    }
    r.addHeader(wiring.traceHeader, r.id);
    if (!passthrough)
        r.addHeader("Accept-Encoding", "identity");
    if (header(headers, "content-type").empty())
        r.removeHeader("Content-Type");
    if (header(headers, "accept").empty())
        r.removeHeader("Accept");
    r.removeHeader("Expect");
}

void InputRelay::launch(const Ref &r, Tick t) {
    if (!r->firstSent) {
        r->firstSent = t;
        inbound.queueWait.record(t - r->birth);
        span(*r, "input", "queue", t - r->birth, {});
    }
    r->running = true;
    runningByModel[r->model].insert(r->id);
    ++r->tries;
    r->attemptCounted = false;
    r->errorSource.clear();
    ++toRouter.attempts;
    toRouter.arrived(t);
    for (const auto &scope : r->scopes) {
        auto &w = windows[scope];
        ++w.active;
        w.hits.push_back(t);
        w.used = ++sequence;
    }
    peakActive = std::max(peakActive, active());
    wiring.step.peakActive = std::max(wiring.step.peakActive, active());
    // The first request after a breaker pause is the single half-open probe for that circuit.
    auto &circuit = windows[r->circuit];
    if (circuit.opens > 0 && !circuit.probing && circuit.blocked <= t) {
        circuit.probing = true;
        r->probing = true;
    }
    const auto h = r->prepare(wiring.router + wiring.prefix + r->client->url,
                              long(std::min(cfg.timeoutMs, std::max<Tick>(1, r->deadline - t))),
                              long(cfg.connectMs));
    curl_easy_setopt(h, CURLOPT_PROXY, cfg.viaProxy.c_str());
    // An explicit proxy must not be bypassed by the host's NO_PROXY environment.
    if (!cfg.viaProxy.empty())
        curl_easy_setopt(h, CURLOPT_NOPROXY, "");
    addRouterHeaders(*r);
    r->client->drained = [job = std::weak_ptr<Job>(r)] {
        if (const auto ref = job.lock())
            ref->resume();
    };
    event(*r, "dispatched");
    if (!r->start(loop, [this, job = std::weak_ptr<Job>(r)](CURLcode code) {
            if (const auto ref = job.lock())
                complete(ref, code);
        }))
        finish(r, "overload", 503);
}

void InputRelay::detach(Job &r) {
    if (!r.running)
        return;
    if (const auto it = runningByModel.find(r.model); it != runningByModel.end()) {
        it->second.erase(r.id);
        if (it->second.empty())
            runningByModel.erase(it);
    }
    for (const auto &scope : r.scopes)
        --windows[scope].active;
    r.client->drained = {};
    r.stop(loop);
    r.running = false;
}
} // namespace anydrip
