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
    for (const auto &[id, r] : jobs)
        if (r->running && std::find(models.begin(), models.end(), r->model) != models.end())
            result.push_back(id);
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

bool InputRelay::eligible(const Job &r, Tick t) {
    if (r.running || r.cancelled || r.due > t)
        return false;
    return std::all_of(r.scopes.begin(), r.scopes.end(),
                       [&](const auto &scope) { return windows[scope].allows(limitsFor(scope), t); });
}

void InputRelay::expire(Tick t) {
    std::vector<Ref> snapshot;
    for (const auto &[id, r] : jobs)
        snapshot.push_back(r);
    for (const auto &r : snapshot) {
        if (!jobs.contains(r->id))
            continue;
        if (r->cancelled || t >= r->deadline || (!r->tries && t >= r->queueUntil)) {
            finish(r, r->cancelled ? "cancelled" : r->tries ? "deadline" : "queue_timeout",
                   r->cancelled ? 499 : 504);
            continue;
        }
        // Another attempt may have extended the provider cooldown. Never wait for a slot that
        // is already known to lie outside this client's budget.
        const auto &circuit = windows[r->scopes[3]];
        const auto limit = r->tries ? r->deadline : std::min(r->deadline, r->queueUntil);
        if (!r->running && circuit.blocked > t && circuit.blocked >= limit) {
            r->code = circuit.blockedStatus;
            finish(r, r->code == 429 ? "quota" : "circuit_open", r->code, circuit.blocked - t);
        }
    }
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
        for (const auto &scope : r->scopes)
            ready = std::max(ready, windows[scope].availableAt(limitsFor(scope), t));
        at = std::min(at, ready);
    }
    return at;
}

void InputRelay::pump() {
    Tick t = now();
    expire(t);
    while (!paused && windows["global"].allows(cfg.global, t)) {
        Ref best;
        // Waiting raises priority so a low-priority client cannot starve; ties go to the
        // least recently served harness, then to the older request.
        auto score = [&](const Ref &r) {
            return std::tuple(r->priority + (t - r->birth) / cfg.agingMs, -windows[r->scopes[1]].used, -r->birth);
        };
        for (const auto &[id, r] : jobs)
            if (eligible(*r, t) && (!best || score(r) > score(best)))
                best = r;
        if (!best)
            break;
        launch(best, t);
        t = now();
    }
    if (t >= nextCleanup) {
        nextCleanup = t + Window::secondMs;
        retryWindow.trimOld(t);
        std::erase_if(windows, [&](auto &entry) {
            auto &w = entry.second;
            w.trimOld(t);
            return w.hits.empty() && !w.active && w.blocked <= t && entry.first != "global";
        });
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
