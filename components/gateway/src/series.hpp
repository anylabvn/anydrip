#pragma once
#include "anydrip/core/base.hpp"
#include <asio.hpp>

namespace anydrip {
// Server-side ring of fixed-interval points so that every console sees the same history.
class Series {
  public:
    using Sample = std::function<J()>;
    Series(asio::io_context &io, int stepSec, int length, Sample sample);
    void configure(int stepSec, int length); // a new step discards points measured with the old one
    void stop();
    J json() const; // {stepSec,points}

  private:
    asio::steady_timer timer;
    int step, length;
    Sample sample;
    std::deque<J> points;
    void arm();
};
} // namespace anydrip
