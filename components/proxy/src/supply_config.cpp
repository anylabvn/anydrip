#include "anydrip/proxy/supply_config.hpp"
#include "anydrip/core/settings.hpp"

namespace anydrip {
namespace {
constexpr Tick msPerSecond = 1000;
constexpr std::size_t bytesPerKiB = 1024;
}

SupplyConfig SupplyConfig::from(const Settings &settings, const std::string &probeOverride) {
    SupplyConfig c;
    const auto admission = settings.text("proxy.admission");
    c.policy.admission = admission == "manual"        ? Admission::Manual
                         : admission == "any-passing" ? Admission::AnyPassing
                                                      : Admission::TrustedSources;
    for (const auto &protocol : settings.json("proxy.protocols"))
        c.policy.protocols.insert(protocol.get<std::string>());
    c.policy.freshMs = settings.integer("proxy.freshSec") * msPerSecond;
    c.policy.quarantineAfter = settings.integer("proxy.failuresToDisable");
    c.policy.recoveryWins = settings.integer("proxy.passesToRestore");
    c.policy.resetMarginMs = settings.integer("proxy.resetMarginSec") * msPerSecond;
    c.policy.blockCooldownMs = settings.integer("proxy.blockCooldownSec") * msPerSecond;
    c.policy.resetAttemptsToFlag = settings.integer("proxy.resetAttemptsToFlag");
    c.probeUrl = probeOverride.empty() ? settings.text("proxy.checkUrl") : probeOverride;
    c.exitIpUrl = settings.text("proxy.exitIpUrl");
    c.checkProvider = settings.flag("proxy.checkProvider");
    c.reserve = settings.integer("proxy.reserve");
    c.checkConcurrency = settings.integer("proxy.checkConcurrency");
    c.checkConcurrencyMin = settings.integer("proxy.checkConcurrencyMin");
    c.checkBatch = settings.integer("proxy.checkBatch");
    c.probeTimeoutMs = settings.integer("proxy.checkTimeoutMs");
    c.fetchConcurrency = settings.integer("proxy.fetchConcurrency");
    c.fetchTimeoutMs = settings.integer("proxy.sourceTimeoutMs");
    c.maxEntries = settings.integer("proxy.maxEndpoints");
    c.sourceBytes = settings.integer("proxy.sourceMaxKiB") * bytesPerKiB;
    c.recheckMs = settings.integer("proxy.recheckSec") * msPerSecond;
    c.sourceRefreshMs = settings.integer("proxy.sourceRefreshSec") * msPerSecond;
    c.backoffMs = settings.integer("proxy.retryBackoffMs");
    c.backoffMaxMs = settings.integer("proxy.retryBackoffMaxSec") * msPerSecond;
    return c;
}
} // namespace anydrip
