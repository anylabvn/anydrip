#include "relay.hpp"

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
    if (!validCredential(t.credential) || !cleanValue(t.userAgent) ||
        !std::all_of(t.identity.begin(), t.identity.end(),
                     [](const auto &h) { return cleanValue(h.first) && cleanValue(h.second); }))
        return refuse("provider_unavailable", 503);
    // Fail closed: a fleet that needs a proxy must never reach the provider directly.
    if (t.proxyRequired && t.proxy.empty() && t.transportProxy.empty())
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
    const auto &t = r.target;
    if (t.auth == OutputTarget::Auth::ApiKey)
        r.addHeader("x-api-key", t.credential);
    else
        r.addHeader("Authorization", "Bearer " + t.credential);
    auto drop = hop(r.client->headers);
    for (const auto &[name, value] : t.identity) {
        r.addHeader(name, value);
        drop.insert(lower(name));
    }
    if (!t.userAgent.empty()) {
        r.addHeader("User-Agent", t.userAgent);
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

void OutputRelay::launch(const Ref &r) {
    const bool shielded = !r->target.transportProxy.empty();
    const auto h = r->prepare(r->target.url, long(cfg.timeoutMs),
                              long(shielded ? cfg.shieldConnectMs : cfg.connectMs));
    const auto &proxy = shielded ? r->target.transportProxy : r->target.proxy;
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
    if (!r->start(loop, [this, job = std::weak_ptr<Job>(r)](CURLcode code) {
            if (const auto ref = job.lock())
                complete(ref, code);
        }))
        finish(r, "overload", 503);
}
} // namespace anydrip
