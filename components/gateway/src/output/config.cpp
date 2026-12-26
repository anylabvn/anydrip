#include "config.hpp"
#include "anydrip/core/settings.hpp"

namespace anydrip {
OutputConfig OutputConfig::from(const Settings &s) {
    OutputConfig c;
    c.timeoutMs = Tick(s.integer("router.providerCallTimeoutSec")) * 1000;
    c.connectMs = s.integer("router.connectMs");
    // Through the loopback relay, "connected" means a proxy route was found within its budget.
    c.shieldConnectMs = std::min<Tick>(c.connectMs, s.integer("output.setupBudgetMs"));
    c.candidatesPerRequest = s.integer("output.candidatesPerRequest");
    c.retryAfterMaxSec = s.integer("router.retryAfterMaxSec");
    c.graceMs = s.integer("system.shutdownGraceMs");
    c.backlogBytes = std::size_t(s.integer("input.clientBacklogKiB")) * 1024;
    c.eventBytes = std::size_t(s.integer("input.maxEventKiB")) * 1024;
    return c;
}
} // namespace anydrip
