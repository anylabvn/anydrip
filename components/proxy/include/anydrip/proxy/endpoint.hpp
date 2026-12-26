#pragma once
#include "anydrip/core/base.hpp"

namespace anydrip {
// Parses "host:port" or "scheme://host:port". A loopback, private or reserved address is
// dropped unless the caller allows it: `local` for an entry typed in by hand, `loopback`
// for a pinned proxy that only ever existed on this machine.
std::string endpoint(std::string raw, std::string scheme = "http", bool local = false, bool loopback = false);

// A source may supply loopback proxies only when the operator marked it trusted and its own
// address is a literal loopback IP. A host name never qualifies; redirects are never followed.
bool loopbackSourceAllowed(bool trusted, const std::string &url);
} // namespace anydrip
