#include "anydrip/network/telemetry.hpp"

namespace anydrip {
J latencyJson(const DurationHistogram &histogram) {
    const auto full = histogram.json();
    if (full.at("count") == 0)
        return nullptr;
    J result = J::object();
    for (const auto *key : {"count", "avgMs", "p50Ms", "p95Ms", "p99Ms", "maxMs"})
        result[key] = full.at(key);
    return result;
}

void ErrorTable::add(const std::string &code) {
    auto &row = rows[code];
    ++row.count;
    row.lastAt = epoch();
}

Tick ErrorTable::count(const std::string &code) const {
    const auto it = rows.find(code);
    return it == rows.end() ? 0 : it->second.count;
}

J ErrorTable::json() const {
    J result = J::array();
    for (const auto &[code, row] : rows)
        result.push_back({{"code", code}, {"count", row.count}, {"lastAt", row.lastAt}});
    return result;
}
} // namespace anydrip
