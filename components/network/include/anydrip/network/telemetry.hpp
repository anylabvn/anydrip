#pragma once
#include "anydrip/core/base.hpp"
#include "anydrip/core/metrics.hpp"

namespace anydrip {
// {count,avgMs,p50Ms,p95Ms,p99Ms,maxMs}; null while there is no sample.
J latencyJson(const DurationHistogram &histogram);

// Failure counts by safe code. Callers pass codes from a closed set, so it stays bounded.
class ErrorTable {
  public:
    void add(const std::string &code);
    Tick count(const std::string &code) const;
    J json() const; // [{code,count,lastAt}]

  private:
    struct Row {
        Tick count = 0, lastAt = 0;
    };
    std::map<std::string, Row> rows;
};
} // namespace anydrip
