#include "anydrip/network/tunnel_config.hpp"
#include "anydrip/core/settings.hpp"

namespace anydrip {
TunnelConfig TunnelConfig::from(const Settings &s) {
    TunnelConfig c;
    c.maxActive = s.integer("output.maxActive");
    c.parallel = s.integer("output.parallelAttempts");
    c.maxAttempts = s.integer("output.maxAttempts");
    c.maxRoutes = s.integer("output.maxRoutes");
    c.connectMs = s.integer("output.connectMs");
    c.budgetMs = s.integer("output.setupBudgetMs");
    c.backupDelayMs = s.integer("output.backupDelayMs");
    c.backupDelayMinMs = s.integer("output.backupDelayMinMs");
    c.backupDelayMaxMs = s.integer("output.backupDelayMaxMs");
    c.pauseMs = s.integer("output.proxyPauseMs");
    c.pauseMaxFactor = s.integer("output.proxyPauseMaxFactor");
    c.routeHistory = s.integer("output.maxHistory");
    c.latencyWeightPercent = s.integer("output.latencyNewWeightPercent");
    c.loadPenaltyPercent = s.integer("output.loadPenaltyPercent");
    c.unmeasuredLatencyMs = s.integer("output.unmeasuredLatencyMs");
    c.adaptive = s.text("output.standbyMode") == "adaptive";
    c.standbyMin = s.integer("output.standbyMin");
    c.standbyMax = s.integer("output.standbyMax");
    c.standbyTotal = s.integer("output.standbyTotal");
    c.standbyTtlMs = s.integer("output.standbyTtlMs");
    c.standbyIdleSec = s.integer("output.standbyIdleSec");
    c.checkMs = s.integer("output.standbyCheckMs");
    c.refillMs = s.integer("output.standbyRefillMs");
    c.retryMs = s.integer("output.standbyRetryMs");
    c.destinationHistory = s.integer("output.maxDestinations");
    c.controlMs = s.integer("system.relayTickMs");
    c.listed = s.integer("system.recentItems");
    return c;
}
} // namespace anydrip
