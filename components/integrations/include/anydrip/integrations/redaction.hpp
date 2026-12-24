#pragma once
#include "anydrip/network/transport.hpp"

namespace anydrip {
bool secretName(std::string key);
void clean(J &j);
void safeConfig(const J &j);

} // namespace anydrip
