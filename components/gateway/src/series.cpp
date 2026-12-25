#include "series.hpp"

namespace anydrip {
Series::Series(asio::io_context &io, int stepSec, int count, Sample take)
    : timer(io), step(stepSec), length(count), sample(std::move(take)) {
    arm();
}

void Series::arm() {
    timer.expires_after(std::chrono::seconds(step));
    timer.async_wait([this](auto ec) {
        if (ec)
            return;
        points.push_back(sample());
        while (points.size() > std::size_t(length))
            points.pop_front();
        arm();
    });
}

void Series::configure(int stepSec, int count) {
    length = count;
    while (points.size() > std::size_t(length))
        points.pop_front();
    if (stepSec == step)
        return;
    step = stepSec;
    points.clear();
    timer.cancel();
    arm();
}

void Series::stop() { timer.cancel(); }

J Series::json() const { return {{"stepSec", step}, {"points", J(points)}}; }
} // namespace anydrip
