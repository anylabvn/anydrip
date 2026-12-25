#pragma once
#include "anydrip/proxy/state.hpp"

namespace anydrip {
class Settings;

struct SupplyConfig {
    ProxyPolicy policy; // trustedSources is filled from the stored sources
    std::string probeUrl;
    int reserve = 0, checkConcurrency = 1, probeTimeoutMs = 0;
    int checkBatch = 1, fetchConcurrency = 1, fetchTimeoutMs = 0, maxEntries = 0;
    std::size_t sourceBytes = 0;
    Tick recheckMs = 0;       // 0: admitted proxies are not rechecked on a timer
    Tick sourceRefreshMs = 0; // 0: sources are fetched only while short of demand
    Tick backoffMs = 0, backoffMaxMs = 0; // pause after a search round that fell short
    static SupplyConfig from(const Settings &settings, const std::string &probeOverride);
};
} // namespace anydrip
