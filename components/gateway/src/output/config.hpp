#pragma once
#include "anydrip/core/base.hpp"

namespace anydrip {
class Settings;

// 9Router -> provider HTTP forwarding parameters, built once per configure.
struct OutputConfig {
    Tick timeoutMs = 0, connectMs = 0, shieldConnectMs = 0, graceMs = 0, firstByteMs = 0;
    int candidatesPerRequest = 4; // how many members one request may try, in order
    int retryAfterMaxSec = 300;   // upstream Retry-After is clamped to this
    std::size_t backlogBytes = 0, eventBytes = 0;
    static OutputConfig from(const Settings &settings);
};
} // namespace anydrip
