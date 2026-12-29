#include "relay.hpp"
#include "../codes.hpp"

namespace anydrip {
namespace {
// Forward API protocol metadata only, never browser, session or router control credentials.
bool protocolHeader(std::string_view name) {
    static constexpr std::string_view names[] = {
        "accept", "accept-language", "content-type", "content-encoding", "user-agent", "x-request-id",
        "request-id", "idempotency-key", "x-idempotency-key", "anthropic-version", "anthropic-beta",
        "openai-organization", "openai-project", "openai-beta", "openai-version"};
    for (const auto fixed : names)
        if (equalsLower(name, fixed))
            return true;
    return startsWithLower(name, "x-stainless-");
}

bool cleanValue(const std::string &value) {
    return std::all_of(value.begin(), value.end(), [](unsigned char c) { return c >= 32 && c != 127; });
}

bool validCredential(const std::string &value) {
    return !value.empty() && std::all_of(value.begin(), value.end(),
                                         [](unsigned char c) { return c >= 33 && c <= 126; });
}

bool validCandidate(const OutputCandidate &candidate) {
    const bool credential = candidate.auth == OutputCandidate::Auth::None || validCredential(candidate.credential);
    return credential && cleanValue(candidate.userAgent) &&
           std::all_of(candidate.identity.begin(), candidate.identity.end(),
                       [](const auto &header) { return cleanValue(header.first) && cleanValue(header.second); });
}

bool hasProxy(const OutputCandidate &candidate) {
    return !candidate.proxy.empty() || !candidate.transportProxy.empty();
}
} // namespace

void OutputRelay::forward(Peer client, OutputTarget target, Correlation correlation, OutputDone done) {
    const auto r = std::make_shared<Job>(wiring.io);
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
    r->policy = {StreamMode::Passthrough, false, true, r->reserved, 0, cfg.backlogBytes, cfg.eventBytes, true, true};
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
    peakActive = std::max(peakActive, int(jobs.size()));
    wiring.step.peakActive = std::max(wiring.step.peakActive, int(jobs.size()));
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
    else if (candidate.auth == OutputCandidate::Auth::Bearer)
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
        if (protocolHeader(name) && !drop.contains(name))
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
    attempt.retryAfterMs = r->retryAfterMs;
    attempt.shielded = !candidate.transportProxy.empty();
    attempt.established = r->established;
    attempt.proxyFailure = r->proxyFailure && !localError(error);
    r->tries.push_back(std::move(attempt));
}

void OutputRelay::armFirstByte(const Ref &r, Tick remaining) {
    if (cfg.firstByteMs <= 0)
        return;
    const Tick wait = std::min(cfg.firstByteMs, remaining);
    r->firstByte.expires_after(std::chrono::milliseconds(std::max<Tick>(1, wait)));
    r->firstByte.async_wait([this, guard = std::weak_ptr<bool>(alive), job = std::weak_ptr<Job>(r)](auto ec) {
        if (ec || guard.expired())
            return;
        const auto ref = job.lock();
        if (!ref || !ref->pending || !jobs.contains(ref->id) || jobs.at(ref->id) != ref)
            return;
        // A held refusal only needs its head to fail over; a normal response is safe once its first
        // body byte has been committed.
        if (ref->ttfb && !(refusalStatus(ref->code) && !ref->client->sent))
            return;
        ref->stop(loop);
        complete(ref, CURLE_OPERATION_TIMEDOUT);
    });
}

void OutputRelay::advance(const Ref &r, const std::string &error, int status) {
    if (r->at < attemptBudget(r->target)) {
        r->failedOver = true;
        ++metrics.switches;
        ++wiring.step.switches;
        event(*r, "failover", error);
        return launch(r);
    }
    finish(r, error, status);
}

void OutputRelay::launch(const Ref &r) {
    const auto budget = attemptBudget(r->target);
    while (r->at < budget) {
        const auto &candidate = r->target.candidates[r->at];
        const auto *previous = r->current;
        const auto previousRoute = r->routeProxy;
        const Tick previousRetryAfter = r->retryAfterMs;
        r->current = &candidate;
        r->routeProxy.clear();
        r->attemptAt = now();
        r->retryAfterMs = 0;
        r->proxyFailure = false;
        r->established = false;
        auto skipped = [&](const std::string &error, int status) {
            record(r, error, status);
            ++r->at;
            if (!r->lastError.empty()) {
                // A skipped candidate never ran: the outcome keeps naming the candidate that failed.
                r->current = previous;
                r->routeProxy = previousRoute;
                r->retryAfterMs = previousRetryAfter;
            }
        };
        if (!validCandidate(candidate)) {
            skipped("invalid_candidate", 0);
            continue;
        }
        if (r->target.proxyRequired && !hasProxy(candidate)) {
            skipped("proxy_unavailable", 503);
            continue;
        }
        r->stop(loop); // detach the previous attempt before reusing the exchange
        r->code = 0;
        const bool shielded = !candidate.transportProxy.empty();
        const auto timeout = r->target.timeoutMs ? r->target.timeoutMs : cfg.timeoutMs;
        const Tick elapsed = now() - r->birth;
        if (elapsed >= timeout)
            return finish(r, "timeout", 504);
        const Tick remaining = timeout - elapsed;
        const auto &proxy = shielded ? candidate.transportProxy : candidate.proxy;
        r->firstByte.cancel();
        r->prepare(candidate.url, long(remaining), long(shielded ? cfg.shieldConnectMs : cfg.connectMs), proxy, shielded);
        addHeaders(*r);
        r->client->expire(int(std::max<Tick>(1, (remaining + 999) / 1000)));
        r->client->drained = [job = std::weak_ptr<Job>(r)] {
            if (const auto ref = job.lock())
                ref->resume();
        };
        ++metrics.attempts;
        event(*r, "dispatched");
        r->pending = true;
        armFirstByte(r, remaining);
        if (!r->start(loop, [this, job = std::weak_ptr<Job>(r)](CURLcode code) {
                if (const auto ref = job.lock())
                    complete(ref, code);
            })) {
            r->pending = false;
            return finish(r, "overload", 503);
        }
        return;
    }
    if (r->hasRefusal) {
        // Every remaining candidate was skipped: the held refusal is the provider's final answer.
        r->current = &r->target.candidates[r->refusalAt];
        return finish(r, r->refusalError, 0);
    }
    if (r->tries.empty())
        return finish(r, "provider_unavailable", 503);
    if (!r->lastError.empty())
        return finish(r, r->lastError, r->lastStatus ? r->lastStatus : 502);
    const auto &last = r->tries.back();
    finish(r, last.error, last.status ? last.status : 502);
}
} // namespace anydrip
