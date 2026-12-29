#pragma once
#include "../exchange.hpp"
#include "../hop_metrics.hpp"
#include "../shared.hpp"
#include "anydrip/network/trace.hpp"
#include "config.hpp"
#include <unordered_map>

namespace anydrip {
// Client -> 9Router: admission, scheduling, bounded retry and response inspection.
class InputRelay {
  public:
    struct Wiring {
        asio::io_context &io;
        std::string router, prefix, traceHeader;
        BufferBudget &budget;
        std::shared_ptr<FlushTracker> flush;
        Sink event, span;
        StepSample &step;
    };
    InputRelay(Wiring, InputConfig);
    ~InputRelay();

    void submit(Peer client);
    void configure(InputConfig);
    void pause();
    void resume(bool drain);
    bool cancel(const std::string &id);
    void beginShutdown();
    bool idle() const { return jobs.empty(); }
    int active() const;
    std::size_t queued() const { return jobs.size() - std::size_t(active()); }
    // Ids of the requests currently at 9Router whose client model is one of `models`.
    std::vector<std::string> runningFor(const std::vector<std::string> &models) const;
    J input(Tick t);  // contract section 4, "input"
    J router(Tick t); // contract section 4, "router" (9Router facts are added by its adapter)

  private:
    struct Job : Exchange {
        std::string path, model, harness, provider, group, circuit, errorSource;
        std::vector<std::string> scopes;
        std::array<RateLimits, 5> limits;
        Tick birth = now(), firstSent = 0, due = birth, deadline = 0, queueUntil = 0, attemptMs = 0;
        int tries = 0, priority = 0;
        bool running = false, cancelled = false, canRetry = false, attemptCounted = false, probing = false;
    };
    using Ref = std::shared_ptr<Job>;
    struct Candidate {
        Ref job;
        std::array<Window *, 5> windows;
        std::array<const RateLimits *, 5> limits;
    };

    Wiring wiring;
    InputConfig cfg;
    CurlLoop loop;
    asio::steady_timer wake;
    std::unordered_map<std::string, Ref> jobs;
    std::unordered_map<std::string, Window> windows;
    std::unordered_map<std::string, std::set<std::string>> runningByModel;
    std::vector<Candidate> candidates;
    Window retryWindow;
    HopMetrics inbound, toRouter;
    int peakActive = 0, peakQueued = 0;
    Tick sequence = 0, nextCleanup = 0;
    bool paused = false, draining = false, scheduled = false;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);

    // admission.cpp
    void classify(Job &) const;
    void refuse(const Ref &, int status, const std::string &error, const std::string &reason, Tick retryMs = 0);
    Tick oldestQueued(Tick t) const;
    Ref victimFor(const Ref &) const;
    void preempt(const Ref &victim);
    // scheduler.cpp
    void schedule(); // coalesced pump on the next turn of the IO loop
    void pump();
    void expire(Tick t);
    const RateLimits &limitsFor(const std::string &scope) const;
    void refreshLimits(Job &) const;
    Tick nextWake(Tick t);
    // attempt.cpp
    void launch(const Ref &, Tick t);
    void detach(Job &);
    void addRouterHeaders(Job &);
    // completion.cpp
    void complete(const Ref &, CURLcode);
    bool retry(const Ref &, const std::string &error, CURLcode, Tick t);
    void finish(const Ref &, const std::string &error, int status = 0, Tick retryMs = 0);
    // telemetry.cpp
    J row(const Job &) const;
    void event(const Job &, const char *phase, const std::string &error = {});
    void span(const Job &, const char *hop, const char *name, Tick ms, const std::string &error) const;
    void recordAttempt(Job &, const std::string &error, int status);
};
} // namespace anydrip
