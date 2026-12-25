#pragma once
#include "anydrip/core/base.hpp"

namespace anydrip {
// Reduces any observed failure to a closed set of codes that is safe to log and to count.
std::string safeError(const std::string &error);
// Decided here (queue, deadline, capacity, caller), not evidence about the far side.
bool localError(const std::string &error);
} // namespace anydrip
