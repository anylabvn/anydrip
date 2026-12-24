#pragma once
#include "anydrip/core/base.hpp"

namespace anydrip {
std::string endpoint(std::string raw, std::string scheme = "http", bool local = false);

} // namespace anydrip
