#pragma once
#include "anydrip/core/base.hpp"

namespace anydrip {
class Settings;

// 9Router -> provider HTTP forwarding parameters, built once per configure.
struct OutputConfig {
    Tick timeoutMs = 0, connectMs = 0, shieldConnectMs = 0, graceMs = 0;
    std::size_t backlogBytes = 0, eventBytes = 0;
    static OutputConfig from(const Settings &settings);
};
} // namespace anydrip
