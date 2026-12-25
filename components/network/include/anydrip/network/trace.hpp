#pragma once
#include "anydrip/core/base.hpp"

namespace anydrip {
using Sink = std::function<void(J)>;

// One hop observation. Never carries bodies, credentials or identity header values.
struct Span {
    std::string trace, hop, name, status, error, fleet, provider, proxy, match;
    Tick at = 0, ms = 0;
    int attempt = 0;
    J json() const; // {trace,hop,name,at,ms,status,error,fleet,provider,proxy,attempt[,match]}
};
} // namespace anydrip
