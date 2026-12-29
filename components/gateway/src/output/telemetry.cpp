#include "relay.hpp"
#include "../codes.hpp"

namespace anydrip {
void OutputRelay::event(const Job &r, const char *phase, const std::string &error) {
    if (!wiring.event)
        return;
    const Tick t = now();
    const auto &candidate = r.candidate();
    const auto proxy = r.usedProxy();
    J entry = {{"id", r.id}, {"trace", r.correlation.trace}, {"stage", "upstream"}, {"area", "request"},
               {"event", phase}, {"error", safeError(error)}, {"errorSource", r.errorSource},
               {"harness", "managed-provider"}, {"fleet", r.target.fleet}, {"provider", candidate.member},
               {"profileId", candidate.member}, {"proxy", proxy.empty() ? "" : "selected"},
               {"status", r.code}, {"totalMs", t - r.birth}, {"ttfbMs", r.ttfb},
               {"committed", r.client->sent}, {"shielded", !candidate.transportProxy.empty()},
               {"established", r.established}, {"attempts", r.tries.size()}};
    if (r.correlation.inferred)
        entry["match"] = "inferred";
    wiring.event(std::move(entry));
}

void OutputRelay::span(const Job &r, Tick ms, const std::string &error) const {
    if (!wiring.span)
        return;
    ms = std::max<Tick>(0, ms);
    const auto &candidate = r.candidate();
    // Credentials in a proxy URL must never reach a span: keep scheme and host only.
    std::string proxy = r.usedProxy();
    if (const auto scheme = proxy.find("://"), at = proxy.rfind('@');
        scheme != std::string::npos && at != std::string::npos)
        proxy.erase(scheme + 3, at - scheme - 2);
    wiring.span(Span{r.correlation.trace, "output", "forward", error.empty() ? "ok" : "error", safeError(error),
                     r.target.fleet, candidate.member, proxy, r.correlation.inferred ? "inferred" : "",
                     epoch() - ms, ms, int(std::max<std::size_t>(1, r.tries.size()))}
                    .json());
}

J OutputRelay::stats(Tick t) {
    J statuses = J::object();
    for (std::size_t code = 100; code < metrics.statuses.size(); ++code)
        if (metrics.statuses[code])
            statuses[std::to_string(code)] = metrics.statuses[code];
    return {{"active", jobs.size()}, {"limit", wiring.limit}, {"peakActive", peakActive},
            {"rate", metrics.rate(t)},
            {"totals", {{"received", metrics.received}, {"accepted", metrics.accepted},
                        {"rejected", metrics.rejected}, {"attempts", metrics.attempts}, {"ok", metrics.ok},
                        {"failed", metrics.failed - metrics.rejected}, {"cancelled", metrics.cancelled},
                        {"failovers", metrics.failovers}, {"switches", metrics.switches},
                        {"transportErrors", metrics.transportErrors},
                        {"responseErrors", metrics.responseErrors}}},
            {"statuses", std::move(statuses)}, {"latency", latencyJson(metrics.latency)},
            {"ttfb", latencyJson(metrics.ttfb)}, {"deadtime", latencyJson(metrics.deadtime)},
            {"failover", latencyJson(metrics.failover)},
            {"errors", metrics.errors.json()}, {"rejections", metrics.rejections.json()}};
}
} // namespace anydrip
