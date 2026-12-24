#pragma once
#include "anydrip/core/base.hpp"

namespace anydrip {
struct Window {
    std::deque<Tick> hits;
    int active = 0, blockedStatus = 503;
    Tick used = 0, blocked = 0;
    int failures = 0;
    void trimOld(Tick t);
    int rate(Tick t);
    bool allows(const J &cfg, Tick t);
};

} // namespace anydrip
