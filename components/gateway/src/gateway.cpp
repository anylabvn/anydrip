#include "anydrip/gateway/gateway.hpp"

namespace anydrip {
using namespace std::chrono_literals;
Gateway::Gateway(asio::io_context &ctx, Options options, J settings, std::function<void(J)> logger)
    : io(ctx), opt(options), cfg(settings), timer(io), log(logger) {
    tick();
}

Gateway::~Gateway() {
    for (auto &[_, r] : jobs)
        if (r->easy)
            curl_multi_remove_handle(multi, r->easy);
    curl_multi_cleanup(multi);
}

J Gateway::info(Job r) {
    Tick t = now();
    return {{"id", r->id},
            {"harness", r->harness},
            {"provider", r->provider},
            {"model", r->model},
            {"group", r->group},
            {"attempt", r->tries},
            {"state", r->running ? "active"
                      : r->tries ? "retry"
                                 : "queued"},
            {"status", r->code},
            {"waitMs", (r->start ? r->start : t) - r->birth},
            {"totalMs", t - r->birth},
            {"upstreamMs", r->last ? t - r->last : 0},
            {"ttfbMs", r->ttfb},
            {"committed", r->c->sent}};
}

void Gateway::event(Job r, std::string phase, std::string err) {
    auto j = info(r);
    j["event"] = phase;
    j["error"] = err;
    j["area"] = "request";
    log(j);
}

void Gateway::beginShutdown() {
    drain = shutdown = true;
    paused = false;
    for (auto &[_, r] : jobs)
        r->deadline = std::min<Tick>(r->deadline, now() + cfg.value("graceMs", 5000));
}

void Gateway::submit(Peer c) {
    auto r = std::make_shared<Request>();
    r->c = c;
    r->path = c->url.substr(0, c->url.find('?'));
    auto &p = r->path;
    if (!(p.starts_with("/v1/") || p.starts_with("/api/v1/") || p.starts_with("/v1beta/") ||
          p.starts_with("/api/v1beta/") || p.starts_with("/v1alpha/")) ||
        p.find("..") != std::string::npos || p.find('\\') != std::string::npos ||
        lower(p).find("%2e") != std::string::npos || lower(p).find("%5c") != std::string::npos) {
        c->fail(404, "route");
        return;
    }
    incoming.hits.push_back(now());
    r->harness = tag(header(c->headers, "x-anydrip-harness"),
                     tag(header(c->headers, "user-agent")
                             .substr(0, header(c->headers, "user-agent").find_first_of(" /")),
                         "default"));
    if (!c->body.empty() &&
        (lower(header(c->headers, "content-type")).find("json") != std::string::npos ||
         c->body.front() == '{'))
        r->model = tag(str(parse(c->body), "model"));
    if (r->model.empty())
        r->model = "unknown";
    auto sep = r->model.find('/');
    r->provider = sep == std::string::npos ? "unknown" : r->model.substr(0, sep);
    r->provider = str(cfg["aliases"], r->provider, r->provider);
    r->group = str(cfg["groups"], r->provider, "default");
    r->priority = cfg["priority"].value(r->harness, 0);
    r->scopes = {"global", "harness:" + r->harness, "model:" + r->model, "provider:" + r->provider,
                 "group:" + r->group};
    r->mode = cfg["mode"];
    r->deadline = r->birth + cfg.value("deadlineMs", 0);
    r->queueUntil = r->birth + cfg.value("waitMs", 0);
    r->inference = p.ends_with("/completions") || p.ends_with("/responses") ||
                   p.ends_with("/messages") || p.ends_with("/embeddings") ||
                   p.ends_with(":generateContent") || p.ends_with(":streamGenerateContent");
    r->canRetry = (c->method == "GET" || c->method == "HEAD" || (c->method == "POST" && r->inference)) &&
                  header(c->headers, "x-anydrip-no-retry") != "1" && r->mode != "passthrough";
    r->cap = 1024 * cfg.value("bufferKiB", 0);
    r->initial = 1024 * cfg.value("initialKiB", 0);
    if (drain || jobs.size() - windows["global"].active >= cfg.at("queue").get<std::size_t>() ||
        consumed + Tick(c->body.size() + r->cap) > cfg.value("memoryMiB", 512) * 1048576LL) {
        event(r, "rejected", drain ? "draining" : "overload");
        ++failed;
        c->fail(503, drain ? "draining" : "overload", r->id);
        return;
    }
    consumed += c->body.size() + r->cap;
    c->cancel = [w = std::weak_ptr<Request>(r)]() {
        if (auto job = w.lock())
            job->cancelled = true;
    };
    jobs[r->id] = r;
    event(r, "accepted");
}

bool Gateway::eligible(Job r, Tick t) {
    if (r->running || r->due > t || r->cancelled)
        return false;
    for (auto &k : r->scopes) {
        auto &w = windows[k];
        if (w.blocked > t)
            return false;
        if (k == "global") {
            if (!w.allows(cfg, t))
                return false;
        } else if (cfg["rules"].contains(k) && !w.allows(cfg["rules"][k], t))
            return false;
    }
    return true;
}

void Gateway::launch(Job r, Tick t) {
    r->running = true;
    if (!r->start)
        r->start = t;
    r->last = t;
    r->ttfb = 0;
    r->tries++;
    r->code = 0;
    r->held.clear();
    r->error.clear();
    r->response.clear();
    r->events = Events{};
    r->paused = r->ready = r->raw = r->sse = r->plain = false;
    for (auto &k : r->scopes) {
        auto &w = windows[k];
        w.active++;
        w.hits.push_back(t);
        w.used = ++seq;
    }
    auto h = r->easy = curl_easy_init();
    auto &c = *r->c;
    std::string url = opt.router + opt.prefix + c.url;
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_PATH_AS_IS, 1L);
    curl_easy_setopt(h, CURLOPT_PROXY, "");
    curl_easy_setopt(h, CURLOPT_PRIVATE, r.get());
    curl_easy_setopt(h, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(
        h, CURLOPT_TIMEOUT_MS,
        long(std::min<Tick>(cfg.value("timeoutMs", 0), std::max<Tick>(1, r->deadline - t))));
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, cfg.at("connectMs").get<long>());
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, Request::onHeader);
    curl_easy_setopt(h, CURLOPT_HEADERDATA, r.get());
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, Request::onData);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, r.get());
    curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, c.method.c_str());
    if (c.method == "HEAD")
        curl_easy_setopt(h, CURLOPT_NOBODY, 1L);
    else if (!c.body.empty() || c.method == "POST" || c.method == "PUT" || c.method == "PATCH") {
        curl_easy_setopt(h, CURLOPT_POSTFIELDS, c.body.c_str());
        curl_easy_setopt(h, CURLOPT_POSTFIELDSIZE, long(c.body.size()));
    }
    auto add = [&](std::string s) { r->fields = curl_slist_append(r->fields, s.c_str()); };
    auto drop = hop(c.headers);
    for (auto &[k, v] : c.headers) {
        auto key = lower(k);
        if (drop.contains(key) || key.starts_with("x-anydrip-") || key.starts_with("x-9r-") ||
            (key == "accept-encoding" && r->mode != "passthrough"))
            continue;
        add(k + (v.empty() ? ";" : ": " + v));
    }
    if (r->mode != "passthrough")
        add("Accept-Encoding: identity");
    if (header(c.headers, "content-type").empty())
        add("Content-Type:");
    if (header(c.headers, "accept").empty())
        add("Accept:");
    add("Expect:");
    curl_easy_setopt(h, CURLOPT_HTTPHEADER, r->fields);
    curl_multi_add_handle(multi, h);
    event(r, "dispatched");
}

void Gateway::detach(Job r) {
    if (!r->running)
        return;
    for (auto &k : r->scopes)
        windows[k].active--;
    curl_multi_remove_handle(multi, r->easy);
    r->clear();
    r->running = false;
}

void Gateway::finish(Job r, std::string err, int status, Tick retryMs) {
    event(r, err.empty() ? "completed" : r->cancelled ? "cancelled" : "failed", err);
    detach(r);
    if (err.empty())
        total++;
    else
        failed++;
    timeTotal += now() - r->birth;
    waitTotal += (r->start ? r->start : now()) - r->birth;
    upTotal += r->last ? now() - r->last : 0;
    consumed -= r->c->body.size() + r->cap;
    jobs.erase(r->id);
    pendingWrites.emplace_back(r->c);
    auto c = r->c;
    c->cancel = {};
    if (c->closed)
        return;
    if (!c->sent && status) {
        if (retryMs > 0)
            c->reply(
                status,
                dump(J{{"error", {{"message", err}, {"type", "gateway_error"}}}, {"request_id", r->id}}),
                "application/json", "Retry-After: " + std::to_string((retryMs + 999) / 1000) + "\r\n");
        else
            c->fail(status, err, r->id);
        return;
    }
    r->commit();
    if ((err.empty() || (!status && r->code >= 400) || (!status && !r->sse)) && c->method != "HEAD" &&
        r->code != 204 && r->code != 304)
        c->send("0\r\n\r\n");
    c->end();
}

void Gateway::complete(Job r, CURLcode result) {
    Tick t = now();
    std::string e = r->error;
    if (e.empty())
        e = netError(result);
    if (!r->raw && e.empty()) {
        if (r->sse)
            e = r->events.finish(r->inference);
        else if (!r->c->sent && r->plain && r->code != 204)
            e = validateJson(r->held, r->path);
        else if (!r->c->sent && r->held.empty())
            e = "empty";
    }
    if (r->code >= 500 && r->code < 600 && !r->held.empty()) {
        auto bodyErr = appError(parse(r->held));
        if (bodyErr == "auth" || bodyErr == "denied" || (bodyErr == "quota" && r->code != 429))
            e = bodyErr;
    }
    auto &circuit = windows[r->scopes[3]];
    Tick delay = retryAfter(header(r->response, "retry-after"));
    if ((r->code == 429 || r->code == 503) && delay && circuit.blocked < t + delay) {
        circuit.blocked = t + delay;
        circuit.blockedStatus = r->code;
    }
    bool can = retryable(e) && r->code != 401 && r->code != 403;
    if (can && r->code != 429 && ++circuit.failures >= cfg.value("breaker", 0)) {
        if (circuit.blocked < t + cfg.value("cooldownMs", 0)) {
            circuit.blocked = t + cfg.value("cooldownMs", 0);
            circuit.blockedStatus = 503;
        }
        circuit.failures = 0;
        event(r, "circuit_open", e);
    } else if (e.empty())
        circuit.failures = 0;
    retries.trimOld(t);
    delay = std::max(delay, Tick(cfg.value("backoffMs", 0)) << (r->tries - 1));
    if (can && r->canRetry && !r->c->sent && !r->cancelled && r->tries <= cfg.value("retries", 0) &&
        int(retries.hits.size()) < cfg.value("retryBudget", 0) &&
        std::max(t + delay, circuit.blocked) < r->deadline) {
        event(r, "retry", e);
        replayed++;
        retries.hits.push_back(t);
        detach(r);
        r->due = t + delay;
        return;
    }
    int status = 0;
    if (!e.empty() && (result != CURLE_OK || r->code < 400) && !r->raw)
        status = e == "auth"      ? 401
                 : e == "denied"  ? 403
                 : e == "quota"   ? 429
                 : e == "timeout" ? 504
                                  : 502;
    if (result != CURLE_OK && !status)
        status = 502;
    finish(r, e, status);
}

void Gateway::tick() {
    Tick t = now();
    std::erase_if(pendingWrites, [](auto &w) {
        auto peer = w.lock();
        return !peer || !peer->queued || peer->closed;
    });
    for (auto it = jobs.begin(); it != jobs.end();) {
        auto r = (it++)->second;
        if (r->cancelled || t >= r->deadline || (!r->tries && t >= r->queueUntil)) {
            finish(r,
                   r->cancelled ? "cancelled"
                   : r->tries   ? "deadline"
                                : "queue_timeout",
                   r->cancelled ? 499 : 504);
            continue;
        }
        // Another in-flight attempt may have extended the provider cooldown.
        // Never wait for a slot known to be outside this client's budget.
        const auto &circuit = windows[r->scopes[3]];
        if (!r->running && circuit.blocked > t &&
            circuit.blocked >= (r->tries ? r->deadline : std::min(r->deadline, r->queueUntil))) {
            r->code = circuit.blockedStatus;
            finish(r, r->code == 429 ? "quota" : "circuit_open", r->code, circuit.blocked - t);
            continue;
        }
        if (r->paused && r->c->queued < 128 * 1024) {
            r->paused = false;
            curl_easy_pause(r->easy, CURLPAUSE_CONT);
        }
    }
    if (!paused)
        while (windows["global"].allows(cfg, t)) {
            Job best;
            auto score = [&](Job x) {
                return std::tuple(x->priority + (t - x->birth) / 5000, -windows[x->scopes[1]].used,
                             -x->birth);
            };
            for (auto &[_, r] : jobs)
                if (eligible(r, t) && (!best || score(r) > score(best)))
                    best = r;
            if (!best)
                break;
            launch(best, t);
        }
    int running = 0;
    curl_multi_perform(multi, &running);
    int count = 0;
    while (auto msg = curl_multi_info_read(multi, &count))
        if (msg->msg == CURLMSG_DONE) {
            Request *p = nullptr;
            curl_easy_getinfo(msg->easy_handle, CURLINFO_PRIVATE, &p);
            auto r = jobs.at(p->id);
            complete(r, msg->data.result);
        }
    if (shutdown && jobs.empty() && pendingWrites.empty()) {
        io.stop();
        return;
    }
    static Tick cleanup = 0;
    if (t >= cleanup) {
        cleanup = t + 1000;
        incoming.trimOld(t);
        for (auto i = windows.begin(); i != windows.end();) {
            auto &w = i->second;
            w.trimOld(t);
            if (w.hits.empty() && !w.active && w.blocked <= t && i->first != "global")
                i = windows.erase(i);
            else
                ++i;
        }
    }
    timer.expires_after(jobs.empty() ? 15ms : 4ms);
    timer.async_wait([this](auto e) {
        if (!e)
            tick();
    });
}

J Gateway::stats() {
    Tick t = now();
    incoming.trimOld(t);
    auto &w = windows["global"];
    w.trimOld(t);
    J list = J::array(), circuits = J::object();
    for (auto &[_, r] : jobs)
        list.push_back(info(r));
    for (auto &[k, x] : windows)
        if (x.blocked > t)
            circuits[k] = x.blocked - t;
    auto n = std::max<Tick>(1, total + failed);
    return {{"pending", list},
            {"paused", paused},
            {"drain", drain},
            {"queued", jobs.size() - w.active},
            {"active", w.active},
            {"success", total},
            {"failed", failed},
            {"retry", replayed},
            {"rps", incoming.rate(t)},
            {"rpm", incoming.hits.size()},
            {"outRps", w.rate(t)},
            {"outRpm", w.hits.size()},
            {"avgWait", waitTotal / n},
            {"avgMs", timeTotal / n},
            {"avgUpstream", upTotal / n},
            {"circuits", circuits}};
}

void Gateway::configure(J settings) {
    cfg = std::move(settings);
}
void Gateway::pause() {
    paused = true;
}
void Gateway::resume(bool drainQueue) {
    paused = false;
    drain = drainQueue;
}
bool Gateway::cancel(const std::string &id) {
    auto job = jobs.find(id);
    if (job == jobs.end())
        return false;
    job->second->cancelled = true;
    return true;
}

} // namespace anydrip
