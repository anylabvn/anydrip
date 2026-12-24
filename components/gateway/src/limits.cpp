#include "anydrip/gateway/limits.hpp"

namespace anydrip {
void Window::trimOld(Tick t) {
    while (!hits.empty() && hits.front() <= t - 60000)
        hits.pop_front();
}

int Window::rate(Tick t) {
    return int(hits.end() - std::upper_bound(hits.begin(), hits.end(), t - 1000));
}

bool Window::allows(const J &cfg, Tick t) {
    trimOld(t);
    int a = cfg.value("active", 0), s = cfg.value("rps", 0), m = cfg.value("rpm", 0);
    return t >= blocked && (!a || active < a) && (!s || rate(t) < s) && (!m || int(hits.size()) < m) &&
           (hits.empty() || t - hits.back() >= cfg.value("gapMs", 0));
}

} // namespace anydrip
