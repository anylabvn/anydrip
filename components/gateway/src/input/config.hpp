#pragma once
#include "../exchange.hpp"
#include "anydrip/gateway/limits.hpp"

namespace anydrip {
class Settings;

// Client -> 9Router scheduling, retry and response parameters, built once per configure.
struct InputConfig {
    RateLimits global;
    std::map<std::string, RateLimits> rules;
    std::map<std::string, std::string> aliases, groups;
    std::map<std::string, int> priority;
    std::size_t queueSize = 0;
    Tick queueWaitMs = 0, deadlineMs = 0, agingMs = 0, graceMs = 0;
    Tick connectMs = 0, timeoutMs = 0, retryDelayMs = 0, breakerPauseMs = 0;
    int retries = 0, retryPerMinute = 0, breakerFailures = 0, listed = 0;
    std::string viaProxy;
    StreamMode mode = StreamMode::Adaptive;
    std::size_t responseBytes = 0, initialBytes = 0, backlogBytes = 0, eventBytes = 0;
    static InputConfig from(const Settings &settings);
};
} // namespace anydrip
