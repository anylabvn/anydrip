#pragma once
#include "anydrip/core/base.hpp"
#include <limits>

namespace anydrip {
// Admission limits of one scope; 0 means no limit.
struct RateLimits {
    int active = 0, rps = 0, rpm = 0, gapMs = 0;
};

// Sliding one-minute record of starts for one scope, plus its concurrency and breaker state.
struct Window {
    static constexpr Tick never = std::numeric_limits<Tick>::max();
    static constexpr Tick secondMs = 1000, minuteMs = 60000;
    std::deque<Tick> hits;
    int active = 0, blockedStatus = 503, failures = 0, opens = 0;
    Tick used = 0, blocked = 0;
    bool probing = false; // a half-open probe is in flight; only its completion frees the circuit
    void trimOld(Tick t);
    int rate(Tick t) const; // starts in the last second
    bool allows(const RateLimits &limits, Tick t);
    // Earliest tick at which a start is permitted; `never` while only a completion can free a slot.
    Tick availableAt(const RateLimits &limits, Tick t);
};
} // namespace anydrip
