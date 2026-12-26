#include "relay.hpp"
#include "../codes.hpp"

namespace anydrip {
namespace {
// Only the public inference API surface may reach 9Router; its management API never does.
bool publicPath(const std::string &path) {
    const bool prefixed = path.starts_with("/v1/") || path.starts_with("/api/v1/") ||
                          path.starts_with("/v1beta/") || path.starts_with("/api/v1beta/") ||
                          path.starts_with("/v1alpha/");
    const auto folded = lower(path);
    return prefixed && path.find("..") == std::string::npos && path.find('\\') == std::string::npos &&
           folded.find("%2e") == std::string::npos && folded.find("%5c") == std::string::npos;
}
} // namespace

void InputRelay::classify(Job &r) const {
    const auto &c = *r.client;
    const auto agent = header(c.headers, "user-agent");
    r.harness = tag(header(c.headers, "x-anydrip-harness"),
                    tag(agent.substr(0, agent.find_first_of(" /")), "default"));
    if (!c.body.empty() && (lower(header(c.headers, "content-type")).find("json") != std::string::npos ||
                            c.body.front() == '{'))
        r.model = tag(str(parseBody(c.body), "model"));
    if (r.model.empty())
        r.model = "unknown";
    const auto slash = r.model.find('/');
    r.provider = slash == std::string::npos ? "unknown" : r.model.substr(0, slash);
    if (const auto alias = cfg.aliases.find(r.provider); alias != cfg.aliases.end())
        r.provider = alias->second;
    const auto group = cfg.groups.find(r.provider);
    r.group = group == cfg.groups.end() ? "default" : group->second;
    const auto priority = cfg.priority.find(r.harness);
    r.priority = priority == cfg.priority.end() ? 0 : priority->second;
    // A name without "/" has no provider to key the circuit by, but one shared "provider:unknown" key
    // would let a 429 for one model stop every other model. Such a name is keyed by itself.
    r.circuit = slash == std::string::npos ? "model:" + r.model : "provider:" + r.provider;
    r.scopes = {"global", "harness:" + r.harness, "model:" + r.model, r.circuit, "group:" + r.group};
}

void InputRelay::refuse(const Ref &r, int status, const std::string &error, const std::string &reason) {
    r->code = status;
    r->errorSource = "gateway";
    ++inbound.rejected;
    inbound.rejections.add(reason);
    inbound.record(status, error, "gateway", now() - r->birth);
    ++wiring.step.errors;
    event(*r, "rejected", error);
    span(*r, "input", "rejected", now() - r->birth, error);
    wiring.flush->track(r->client);
    r->client->fail(status, error, r->id);
}

void InputRelay::submit(Peer client) {
    const auto r = std::make_shared<Job>();
    r->client = std::move(client);
    r->id = uid();
    ++inbound.received;
    ++wiring.step.inbound;
    inbound.arrived(r->birth);
    r->path = r->client->url.substr(0, r->client->url.find('?'));
    if (!publicPath(r->path))
        return refuse(r, 404, "route", "route");
    classify(*r);
    const auto &c = *r->client;
    const auto &p = r->path;
    const bool inference = p.ends_with("/completions") || p.ends_with("/responses") || p.ends_with("/messages") ||
                           p.ends_with("/embeddings") || p.ends_with(":generateContent") ||
                           p.ends_with(":streamGenerateContent");
    r->policy = {cfg.mode,           inference, false, cfg.responseBytes, cfg.initialBytes,
                 cfg.backlogBytes,   cfg.eventBytes};
    r->deadline = r->birth + cfg.deadlineMs;
    r->queueUntil = r->birth + cfg.queueWaitMs;
    r->canRetry = (c.method == "GET" || c.method == "HEAD" || (c.method == "POST" && inference)) &&
                  header(c.headers, "x-anydrip-no-retry") != "1" && cfg.mode != StreamMode::Passthrough;
    if (draining)
        return refuse(r, 503, "draining", "draining");
    if (queued() >= cfg.queueSize)
        return refuse(r, 503, "overload", "queue_full");
    const auto reservation = Tick(c.body.size() + r->policy.cap);
    if (!wiring.budget.fits(reservation))
        return refuse(r, 503, "overload", "memory_full");
    wiring.budget.reserved += reservation;
    r->client->cancel = [this, guard = std::weak_ptr<bool>(alive), job = std::weak_ptr<Job>(r)] {
        if (const auto ref = job.lock(); ref && !guard.expired()) {
            ref->cancelled = true;
            schedule();
        }
    };
    jobs[r->id] = r;
    ++inbound.accepted;
    event(*r, "accepted");
    schedule();
}
} // namespace anydrip
