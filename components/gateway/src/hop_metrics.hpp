#pragma once
#include "anydrip/gateway/limits.hpp"
#include "anydrip/network/telemetry.hpp"

namespace anydrip {
// Counters of one hop since process start. Hops are never added together.
struct HopMetrics {
    Tick received = 0, accepted = 0, rejected = 0, attempts = 0, ok = 0, failed = 0, cancelled = 0,
         retried = 0, transportErrors = 0, responseErrors = 0, breakerTrips = 0, failovers = 0,
         switches = 0;
    Window traffic; // starts in the last minute, for rates
    ErrorTable errors, rejections;
    std::array<Tick, 600> statuses{};
    DurationHistogram latency, ttfb, deadtime, queueWait, failover;

    void arrived(Tick t) { traffic.hits.push_back(t); }
    void record(int status, const std::string &error, const std::string &source, Tick ms,
                bool wasCancelled = false, Tick ttfbMs = 0);
    J rate(Tick t);
};

// What happened during one series step.
struct StepSample {
    Tick inbound = 0, outbound = 0, errors = 0, failovers = 0, switches = 0, breakerTrips = 0, retried = 0;
    int peakActive = 0, peakQueued = 0;
    DurationHistogram latency, ttfb, deadtime;
};
} // namespace anydrip
