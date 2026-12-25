#pragma once
#include "anydrip/core/base.hpp"
#include <optional>

namespace anydrip::tunnel {
// Canonical host:port of a CONNECT request, or nothing when it is malformed or would loop back
// into the listener on localPort.
std::optional<std::string> parseAuthority(const std::string &value, unsigned short localPort);
// scheme://host:port without credentials; empty when the proxy URL is not usable.
std::string safeProxy(const std::string &proxy);
} // namespace anydrip::tunnel
