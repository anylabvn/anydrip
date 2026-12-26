#pragma once
#include "../exchange.hpp"
#include "../hop_metrics.hpp"
#include "../shared.hpp"
#include "anydrip/gateway/output_target.hpp"
#include "anydrip/network/trace.hpp"
#include "config.hpp"

namespace anydrip {
// 9Router -> provider: forwards each authenticated bridge call across the ordered candidate list it
// was given, streams the answer back and reports what every attempt produced. Candidates fail over
// inside one exchange until one serves; once any byte reached the client the exchange is never
// replayed, so a member leaving rotation mid-flight cannot produce a mixed response.
class OutputRelay {
  public:
    struct Wiring {
        asio::io_context &io;
        int limit; // concurrent forwards
        BufferBudget &budget;
        std::shared_ptr<FlushTracker> flush;
        Sink event, span;
        StepSample &step;
    };
    OutputRelay(Wiring, OutputConfig);
    ~OutputRelay();

    void forward(Peer client, OutputTarget target, Correlation correlation, OutputDone done);
    void reject(Peer client, const OutputTarget &target, const std::string &error, int status, Tick retryMs,
                const Correlation &correlation);
    void route(const std::string &requestId, const std::string &proxy);
    void configure(OutputConfig);
    void beginShutdown();
    bool idle() const { return jobs.empty(); }
    J stats(Tick t); // contract section 4, "output.http"

  private:
    struct Job : Exchange {
        OutputTarget target;
        Correlation correlation;
        OutputDone done;
        std::string errorSource;
        Tick birth = now();
        Tick attemptAt = 0;    // when the current candidate attempt began
        Tick retryAfterMs = 0; // largest upstream Retry-After seen across attempts
        std::size_t at = 0;    // index of the candidate being attempted
        const OutputCandidate *current = nullptr; // last candidate launched or skipped
        std::string routeProxy;                   // raw route the tunnel race actually won, for blame
        std::vector<OutputAttempt> tries;
        std::size_t reserved = 0;
        bool cancelled = false, proxyFailure = false, pending = false; // pending: attempt in flight

        // The candidate events, spans and the outcome must name: the one the exchange is on, or for
        // refusal jobs that never launched, the first would-be candidate.
        const OutputCandidate &candidate() const {
            static const OutputCandidate none;
            if (current)
                return *current;
            if (target.candidates.empty())
                return none;
            return target.candidates[std::min(at, target.candidates.size() - 1)];
        }
        std::string usedProxy() const { return routeProxy.empty() ? candidate().proxy : routeProxy; }
    };
    using Ref = std::shared_ptr<Job>;

    Wiring wiring;
    OutputConfig cfg;
    CurlLoop loop;
    asio::steady_timer grace;
    std::map<std::string, Ref> jobs;
    HopMetrics metrics;
    bool draining = false;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);

    // forward.cpp
    void launch(const Ref &);
    std::size_t attemptBudget(const OutputTarget &) const; // candidates one exchange may try
    void record(const Ref &, const std::string &error, int status); // append one OutputAttempt
    void advance(const Ref &, const std::string &error, int status); // next candidate or final failure
    void addHeaders(Job &);
    // completion.cpp
    void complete(const Ref &, CURLcode);
    void finish(const Ref &, const std::string &error, int status);
    void report(const Job &, const std::string &error, int status, const OutputDone &) const;
    // telemetry.cpp
    void event(const Job &, const char *phase, const std::string &error = {});
    void span(const Job &, Tick ms, const std::string &error) const;
};
} // namespace anydrip
