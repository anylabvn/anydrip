#pragma once
#include "anydrip/core/base.hpp"
#include <limits>

namespace anydrip {
// Fixed-memory, since-start durations. Quantiles are bucket upper bounds, not
// interpolated samples; the observed maximum tightens the terminal bucket.
class DurationHistogram {
    inline static constexpr std::array<Tick, 44> bounds{
        0, 1, 2, 3, 4, 5, 7, 10, 15, 20, 30, 50, 75, 100, 150, 200,
        300, 500, 750, 1000, 1500, 2000, 3000, 5000, 7500, 10000,
        15000, 20000, 30000, 45000, 60000, 90000, 120000, 180000,
        300000, 600000, 900000, 1800000, 3600000, 7200000, 14400000,
        28800000, 86400000, std::numeric_limits<Tick>::max()};
    std::array<Tick, bounds.size()> buckets{};
    Tick samples = 0, minimum = 0, maximum = 0;
    long double sum = 0;

    J quantile(int percent) const {
        if (!samples) return nullptr;
        const Tick rank = (samples / 100) * percent +
                          ((samples % 100) * percent + 99) / 100;
        Tick cumulative = 0;
        for (std::size_t i = 0; i < buckets.size(); ++i) {
            cumulative += buckets[i];
            if (cumulative >= rank) return std::min(bounds[i], maximum);
        }
        return maximum;
    }

  public:
    void record(Tick ms) {
        ms = std::max<Tick>(0, ms);
        if (!samples) minimum = maximum = ms;
        else { minimum = std::min(minimum, ms); maximum = std::max(maximum, ms); }
        ++samples;
        sum += ms;
        ++buckets[std::lower_bound(bounds.begin(), bounds.end(), ms) - bounds.begin()];
    }
    J json() const {
        return {{"count", samples}, {"avgMs", samples ? J(double(sum / samples)) : J(nullptr)},
                {"minMs", samples ? J(minimum) : J(nullptr)},
                {"maxMs", samples ? J(maximum) : J(nullptr)},
                {"p50Ms", quantile(50)}, {"p95Ms", quantile(95)},
                {"p99Ms", quantile(99)}, {"approximate", true}};
    }
};
J processUsage();

} // namespace anydrip
