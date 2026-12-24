#pragma once
#include "anydrip/core/base.hpp"
#include <curl/curl.h>

namespace anydrip {
std::string netError(CURLcode code);

} // namespace anydrip
