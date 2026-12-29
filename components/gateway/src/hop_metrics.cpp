#include "hop_metrics.hpp"
#include "codes.hpp"

namespace anydrip {
void HopMetrics::record(int status, const std::string &error, const std::string &source, Tick ms,
                        bool wasCancelled, Tick ttfbMs) {
    const auto code = safeError(error);
    latency.record(ms);
    if (ttfbMs > 0)
        ttfb.record(ttfbMs);
    if (code.empty() && status >= 200 && status < 400)
        ++ok;
    else
        ++failed;
    if (wasCancelled)
        ++cancelled;
    if (status >= 100 && status <= 599)
        ++statuses[std::size_t(status)];
    if (!code.empty())
        errors.add(code);
    if (source.ends_with("_transport"))
        ++transportErrors;
    if (source == "router_response" || source == "provider_response")
        ++responseErrors;
}

J HopMetrics::rate(Tick t) {
    traffic.trimOld(t);
    return {{"rps", traffic.rate(t)}, {"rpm", traffic.hits.size()}};
}
} // namespace anydrip
