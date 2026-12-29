#pragma once
#include "anydrip/network/telemetry.hpp"

namespace anydrip::tunnel {
// Counters since process start. "candidates" are individual dials; "sessions" are admitted CONNECTs.
struct Metrics {
    struct Dials {
        Tick attempts = 0, ready = 0, failed = 0, cancelled = 0;
        J json() const;
    };
    Tick requests = 0, accepted = 0, rejected = 0, opened = 0, failed = 0, completed = 0,
         cleanClosed = 0, cancelled = 0, shutdownSessions = 0, sessionFailures = 0, warmHits = 0,
         racedWins = 0, cooldownSkipped = 0, bytesUp = 0, bytesDown = 0, refilled = 0, retired = 0,
         routeTrips = 0, peakSessions = 0;
    Dials foreground, background;
    DurationHistogram setup; // successful user CONNECT responses only
    ErrorTable errors, rejections, closes, retirements;
    J totals() const;
};
} // namespace anydrip::tunnel
