#include "anydrip/gateway/limits.hpp"

namespace anydrip {
void Window::trimOld(Tick t) {
    while (!hits.empty() && hits.front() <= t - minuteMs)
        hits.pop_front();
}

int Window::rate(Tick t) const {
    return int(hits.end() - std::upper_bound(hits.begin(), hits.end(), t - secondMs));
}

bool Window::allows(const RateLimits &limits, Tick t) { return availableAt(limits, t) <= t; }

Tick Window::availableAt(const RateLimits &limits, Tick t) {
    trimOld(t);
    if (limits.active && active >= limits.active)
        return never;
    if (probing)
        return never;
    Tick at = std::max(t, blocked);
    if (limits.rps && rate(t) >= limits.rps)
        at = std::max(at, hits[hits.size() - std::size_t(limits.rps)] + secondMs);
    if (limits.rpm && int(hits.size()) >= limits.rpm)
        at = std::max(at, hits[hits.size() - std::size_t(limits.rpm)] + minuteMs);
    if (!hits.empty() && limits.gapMs)
        at = std::max(at, hits.back() + limits.gapMs);
    return at;
}
} // namespace anydrip
