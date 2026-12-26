#include "relay.hpp"
#include "../codes.hpp"

namespace anydrip {
namespace {
// Forward API protocol metadata only, never browser, session or router control credentials.
bool protocolHeader(const std::string &key) {
    static const std::set<std::string> names = {
        "accept", "accept-language", "content-type", "content-encoding", "user-agent", "x-request-id",
        "request-id", "idempotency-key", "x-idempotency-key", "anthropic-version", "anthropic-beta",
        "openai-organization", "openai-project", "openai-beta", "openai-version"};
    return names.contains(key) || key.starts_with("x-stainless-");
}

bool cleanValue(const std::string &value) {
    return std::all_of(value.begin(), value.end(), [](unsigned char c) { return c >= 32 && c != 127; });
}

bool validCredential(const std::string &value) {
    return !value.empty() && std::all_of(value.begin(), value.end(),
                                         [](unsigned char c) { return c >= 33 && c <= 126; });
}

bool validCandidate(const OutputCandidate &candidate) {
    return validCredential(candidate.credential) && cleanValue(candidate.userAgent) &&
           std::all_of(candidate.identity.begin(), candidate.identity.end(),
                       [](const auto &header) { return cleanValue(header.first) && cleanValue(header.second); });
}

bool hasProxy(const OutputCandidate &candidate) {
    return !candidate.proxy.empty() || !candidate.transportProxy.empty();
}
} // namespace

void OutputRelay::forward(Peer client, OutputTarget target, Correlation correlation, OutputDone done) {
    const auto r = std::make_shared<Job>();
    r->client = std::move(client);
    r->id = target.requestId.empty() ? uid() : target.requestId;
    r->target = std::move(target);
    r->correlation = std::move(correlation);
    auto refuse = [&](const std::string &error, int status) {
        report(*r, error, status, done); // before the error reply: nothing was relayed
        reject(r->client, r->target, error, status, 0, r->correlation);
    };
    if (r->client->closed || r->client->sent) {
        r->cancelled = true;
        report(*r, "cancelled", 499, done);
        return;
    }
    const auto &t = r->target;
    if (t.candidates.empty() || !validCandidate(t.candidates.front()))
        return refuse("provider_unavailable", 503);
    // Fail closed: a fleet that needs a proxy must never reach the provider directly.
    if (t.proxyRequired && std::none_of(t.candidates.begin(), t.candidates.end(), hasProxy))
        return refuse("proxy_unavailable", 503);
    if (jobs.contains(r->id))
        return refuse("overload", 503);
    r->reserved = r->client->body.size() + cfg.backlogBytes + CURL_MAX_WRITE_SIZE;
    if (draining || jobs.size() >= std::size_t(wiring.limit) || !wiring.budget.fits(Tick(r->reserved)))
        return refuse(draining ? "draining" : "overload", 503);
    wiring.budget.reserved += Tick(r->reserved);
    r->done = std::move(done);
    r->policy = {StreamMode::Passthrough, false, true, r->reserved, 0, cfg.backlogBytes, cfg.eventBytes};
    r->client->cancel = [this, guard = std::weak_ptr<bool>(alive), job = std::weak_ptr<Job>(r)] {
        asio::post(wiring.io, [this, guard, job] {
            const auto ref = job.lock();
            if (guard.expired() || !ref || !jobs.contains(ref->id) || jobs.at(ref->id) != ref)
                return;
            ref->cancelled = true;
            finish(ref, "cancelled", 499);
        });
    };
    jobs[r->id] = r;
    ++metrics.received;
    ++metrics.accepted;
    ++wiring.step.outbound;
    metrics.arrived(now());
    event(*r, "accepted");
    launch(r);
}

void OutputRelay::addHeaders(Job &r) {
    const auto &candidate = r.candidate();
    if (candidate.auth == OutputCandidate::Auth::ApiKey)
        r.addHeader("x-api-key", candidate.credential);
    else
        r.addHeader("Authorization", "Bearer " + candidate.credential);
    auto drop = hop(r.client->headers);
    for (const auto &[name, value] : candidate.identity) {
        r.addHeader(name, value);
        drop.insert(lower(name));
    }
    if (!candidate.userAgent.empty()) {
        r.addHeader("User-Agent", candidate.userAgent);
        drop.insert("user-agent");
    }
    for (const auto &[name, value] : r.client->headers) {
        const auto key = lower(name);
        if (protocolHeader(key) && !drop.contains(key))
            r.addHeader(name, value);
    }
    r.addHeader("Accept-Encoding", "identity");
    if (header(r.client->headers, "content-type").empty())
        r.removeHeader("Content-Type");
    if (header(r.client->headers, "accept").empty())
        r.removeHeader("Accept");
    r.removeHeader("Expect");
}

std::size_t OutputRelay::attemptBudget(const OutputTarget &target) const {
    const auto cap = std::size_t(std::max(1, cfg.candidatesPerRequest));
    return std::min(target.candidates.size(), cap);
}

void OutputRelay::record(const Ref &r, const std::string &error, int status) {
    const auto &candidate = r->candidate();
    OutputAttempt attempt;
    attempt.member = candidate.member;
    attempt.proxy = r->usedProxy();
    attempt.error = safeError(error);
    attempt.status = status;
    attempt.ms = r->attemptAt ? std::max<Tick>(0, now() - r->attemptAt) : 0;
    r->tries.push_back(std::move(attempt));
}

void OutputRelay::advance(const Ref &r, const std::string &error, int status) {
    if (r->at < attemptBudget(r->target))
        return launch(r);
    finish(r, error, status);
}

void OutputRelay::launch(const Ref &r) {
    const auto budget = attemptBudget(r->target);
    while (r->at < budget) {
        const auto &candidate = r->target.candidates[r->at];
        r->current = &candidate;
        r->routeProxy.clear();
        r->attemptAt = now();
        if (!validCandidate(candidate)) {
            record(r, "invalid_candidate", 0);
            ++r->at;
            continue;
        }
        if (r->target.proxyRequired && !hasProxy(candidate)) {
            record(r, "proxy_unavailable", 503);
            ++r->at;
            continue;
        }
        r->stop(loop); // detach the previous attempt before reusing the exchange
        const bool shielded = !candidate.transportProxy.empty();
        const auto h = r->prepare(candidate.url, long(cfg.timeoutMs),
                                  long(shielded ? cfg.shieldConnectMs : cfg.connectMs));
        const auto &proxy = shielded ? candidate.transportProxy : candidate.proxy;
        // An empty value disables environment proxies; an explicit one ignores NO_PROXY.
        curl_easy_setopt(h, CURLOPT_PROXY, proxy.c_str());
        curl_easy_setopt(h, CURLOPT_NOPROXY, "");
        if (shielded) {
            // The loopback relay only speaks CONNECT, including for a plain HTTP origin.
            curl_easy_setopt(h, CURLOPT_HTTPPROXYTUNNEL, 1L);
            // Its authentication is per request: a cached connection would keep the route reserved.
            curl_easy_setopt(h, CURLOPT_FORBID_REUSE, 1L);
        }
        curl_easy_setopt(h, CURLOPT_SUPPRESS_CONNECT_HEADERS, 1L);
        curl_easy_setopt(h, CURLOPT_HEADEROPT, CURLHEADER_SEPARATE);
        addHeaders(*r);
        r->client->expire(int(cfg.timeoutMs / 1000));
        r->client->drained = [job = std::weak_ptr<Job>(r)] {
            if (const auto ref = job.lock())
                ref->resume();
        };
        ++metrics.attempts;
        event(*r, "dispatched");
        r->pending = true;
        if (!r->start(loop, [this, job = std::weak_ptr<Job>(r)](CURLcode code) {
                if (const auto ref = job.lock())
                    complete(ref, code);
            })) {
            r->pending = false;
            return finish(r, "overload", 503);
        }
        return;
    }
    if (r->tries.empty())
        return finish(r, "provider_unavailable", 503);
    const auto &last = r->tries.back();
    finish(r, last.error, last.status ? last.status : 502);
}
} // namespace anydrip
