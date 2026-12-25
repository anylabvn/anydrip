#pragma once
#include "../exchange.hpp"
#include "../hop_metrics.hpp"
#include "../shared.hpp"
#include "anydrip/gateway/output_target.hpp"
#include "anydrip/network/trace.hpp"
#include "config.hpp"

namespace anydrip {
// 9Router -> provider: forwards each authenticated bridge call exactly once through the proxy it
// was given, streams the answer back and reports what happened. Never retries or reroutes.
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
        std::size_t reserved = 0;
        bool cancelled = false, proxyFailure = false;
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
