#include "relay.hpp"

namespace anydrip {
InputRelay::InputRelay(Wiring w, InputConfig config)
    : wiring(std::move(w)), cfg(std::move(config)), loop(wiring.io), wake(wiring.io) {}

InputRelay::~InputRelay() {
    alive.reset();
    while (!jobs.empty()) {
        const auto r = jobs.begin()->second;
        r->cancelled = true;
        finish(r, "cancelled", 499);
    }
}

void InputRelay::configure(InputConfig config) {
    cfg = std::move(config);
    for (auto &[id, r] : jobs)
        refreshLimits(*r);
    schedule();
}

void InputRelay::pause() { paused = true; }

void InputRelay::resume(bool drain) {
    paused = false;
    draining = drain;
    schedule();
}

bool InputRelay::cancel(const std::string &id) {
    const auto it = jobs.find(id);
    if (it == jobs.end())
        return false;
    it->second->cancelled = true;
    schedule();
    return true;
}

void InputRelay::beginShutdown() {
    draining = true;
    paused = false;
    for (const auto &[id, r] : jobs)
        r->deadline = std::min(r->deadline, now() + cfg.graceMs);
    schedule();
}

int InputRelay::active() const {
    const auto it = windows.find("global");
    return it == windows.end() ? 0 : it->second.active;
}

std::vector<std::string> InputRelay::runningFor(const std::vector<std::string> &models) const {
    std::vector<std::string> result;
    for (const auto &model : models) {
        const auto it = runningByModel.find(model);
        if (it == runningByModel.end())
            continue;
        for (const auto &id : it->second)
            if (std::find(result.begin(), result.end(), id) == result.end())
                result.push_back(id);
    }
    return result;
}

void InputRelay::schedule() {
    if (std::exchange(scheduled, true))
        return;
    asio::post(wiring.io, [this, guard = std::weak_ptr<bool>(alive)] {
        if (guard.expired())
            return;
        scheduled = false;
        pump();
    });
}

const RateLimits &InputRelay::limitsFor(const std::string &scope) const {
    static const RateLimits unlimited;
    if (scope == "global")
        return cfg.global;
    const auto it = cfg.rules.find(scope);
    return it == cfg.rules.end() ? unlimited : it->second;
}

void InputRelay::refreshLimits(Job &r) const {
    const auto count = std::min(r.scopes.size(), r.limits.size());
    for (std::size_t i = 0; i < count; ++i)
        r.limits[i] = limitsFor(r.scopes[i]);
}

void InputRelay::expire(Tick t) {
    struct Expired {
        Ref job;
        const char *error;
        int status;
        Tick retryMs;
    };
    std::vector<Expired> expired;
    for (const auto &[id, r] : jobs) {
        if (r->cancelled || t >= r->deadline || (!r->tries && t >= r->queueUntil)) {
            expired.push_back({r, r->cancelled ? "cancelled" : r->tries ? "deadline" : "queue_timeout",
                               r->cancelled ? 499 : 504, 0});
            continue;
        }
        // Another attempt may have extended the provider cooldown. Never wait for a slot that
        // is already known to lie outside this client's budget.
        const auto &circuit = windows[r->circuit];
        const auto limit = r->tries ? r->deadline : std::min(r->deadline, r->queueUntil);
        if (!r->running && circuit.blocked > t && circuit.blocked >= limit) {
            r->code = circuit.blockedStatus;
            expired.push_back({r, r->code == 429 ? "quota" : "circuit_open", r->code, circuit.blocked - t});
        }
    }
    for (const auto &entry : expired)
        if (jobs.contains(entry.job->id))
            finish(entry.job, entry.error, entry.status, entry.retryMs);
}

Tick InputRelay::nextWake(Tick t) {
    Tick at = Window::never;
    for (const auto &[id, r] : jobs) {
        at = std::min(at, r->deadline);
        if (!r->tries)
            at = std::min(at, r->queueUntil);
        if (r->running || paused)
            continue;
        Tick ready = r->due;
        const auto count = std::min(r->scopes.size(), r->limits.size());
        for (std::size_t i = 0; i < count; ++i)
            ready = std::max(ready, windows[r->scopes[i]].availableAt(r->limits[i], t));
        at = std::min(at, ready);
    }
    return at;
}

void InputRelay::pump() {
    Tick t = now();
    expire(t);
    // Resolve each waiting job's scope windows once per pump. Launching a job only changes that
    // job's own scopes, so the cached pointers stay valid for the whole selection loop.
    candidates.clear();
    candidates.reserve(jobs.size());
    for (const auto &[id, r] : jobs) {
        if (r->running || r->cancelled)
            continue;
        Candidate c{r, {}, {}};
        const auto count = std::min(r->scopes.size(), c.windows.size());
        for (std::size_t i = 0; i < count; ++i) {
            c.windows[i] = &windows[r->scopes[i]];
            c.limits[i] = &r->limits[i];
        }
        candidates.push_back(std::move(c));
    }
    auto allows = [](const Candidate &c, Tick at) {
        const auto count = std::min(c.job->scopes.size(), c.windows.size());
        for (std::size_t i = 0; i < count; ++i)
            if (!c.windows[i]->allows(*c.limits[i], at))
                return false;
        return true;
    };
    while (!paused && windows["global"].allows(cfg.global, t)) {
        Candidate *best = nullptr;
        // Waiting raises priority so a low-priority client cannot starve; ties go to the
        // least recently served harness, then to the older request.
        auto score = [&](const Candidate &c) {
            const auto &r = c.job;
            const Tick used = c.windows[1] ? c.windows[1]->used : 0;
            return std::tuple(r->priority + (t - r->birth) / cfg.agingMs, -used, -r->birth);
        };
        for (auto &c : candidates) {
            const auto &r = c.job;
            if (r->running || r->cancelled || r->due > t || !jobs.contains(r->id) || !allows(c, t))
                continue;
            if (!best || score(c) > score(*best))
                best = &c;
        }
        if (!best)
            break;
        launch(best->job, t);
        t = now();
    }
    candidates.clear();
    if (t >= nextCleanup) {
        nextCleanup = t + Window::secondMs;
        retryWindow.trimOld(t);
        for (auto it = windows.begin(); it != windows.end();) {
            auto &w = it->second;
            w.trimOld(t);
            if (w.hits.empty() && !w.active && !w.probing && w.blocked <= t && it->first != "global")
                it = windows.erase(it);
            else
                ++it;
        }
    }
    wake.cancel();
    const auto at = nextWake(t);
    if (at == Window::never)
        return;
    wake.expires_after(std::chrono::milliseconds(std::max<Tick>(1, at - t)));
    wake.async_wait([this, guard = std::weak_ptr<bool>(alive)](auto ec) {
        if (!ec && !guard.expired())
            pump();
    });
}
} // namespace anydrip
