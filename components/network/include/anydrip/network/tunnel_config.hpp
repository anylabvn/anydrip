#pragma once
#include "anydrip/core/base.hpp"

namespace anydrip {
class Settings;

// Proxy tunnel transport parameters, built once per configure.
struct TunnelConfig {
    int maxActive = 0, parallel = 0, maxAttempts = 0, maxRoutes = 0, connectMs = 0, budgetMs = 0;
    int backupDelayMs = 0, backupDelayMinMs = 0, backupDelayMaxMs = 0;
    int pauseMs = 0, pauseMaxFactor = 0, routeHistory = 0;
    int latencyWeightPercent = 0, loadPenaltyPercent = 0, unmeasuredLatencyMs = 0;
    bool adaptive = false;
    int standbyMin = 0, standbyMax = 0, standbyTotal = 0, standbyTtlMs = 0, standbyIdleSec = 0;
    int checkMs = 0, refillMs = 0, retryMs = 0, destinationHistory = 0, controlMs = 0, listed = 0;
    static TunnelConfig from(const Settings &settings);
};
} // namespace anydrip
