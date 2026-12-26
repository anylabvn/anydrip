#pragma once
#include "../exchange.hpp"
#include "../hop_metrics.hpp"
#include "../shared.hpp"
#include "anydrip/network/trace.hpp"
#include "config.hpp"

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
        Tick birth = now(), firstSent = 0, due = birth, deadline = 0, queueUntil = 0;
        int tries = 0, priority = 0;
        bool running = false, cancelled = false, canRetry = false, attemptCounted = false;
    };
    using Ref = std::shared_ptr<Job>;

    Wiring wiring;
    InputConfig cfg;
    CurlLoop loop;
    asio::steady_timer wake;
    std::map<std::string, Ref> jobs;
    std::map<std::string, Window> windows;
    Window retryWindow;
    HopMetrics inbound, toRouter;
    Tick sequence = 0, nextCleanup = 0;
    bool paused = false, draining = false, scheduled = false;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);

    // admission.cpp
    void classify(Job &) const;
    void refuse(const Ref &, int status, const std::string &error, const std::string &reason);
    // scheduler.cpp
    void schedule(); // coalesced pump on the next turn of the IO loop
    void pump();
    void expire(Tick t);
    bool eligible(const Job &, Tick t);
    const RateLimits &limitsFor(const std::string &scope) const;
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
