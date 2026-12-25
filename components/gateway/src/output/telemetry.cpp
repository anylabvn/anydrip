#include "relay.hpp"
#include "../codes.hpp"

namespace anydrip {
void OutputRelay::event(const Job &r, const char *phase, const std::string &error) {
    if (!wiring.event)
        return;
    const Tick t = now();
    J entry = {{"id", r.id}, {"trace", r.correlation.trace}, {"stage", "upstream"}, {"area", "request"},
               {"event", phase}, {"error", safeError(error)}, {"errorSource", r.errorSource},
               {"harness", "managed-provider"}, {"fleet", r.target.fleet}, {"provider", r.target.provider},
               {"profileId", r.target.provider}, {"proxy", r.target.proxy.empty() ? "" : "selected"},
               {"status", r.code}, {"totalMs", t - r.birth}, {"ttfbMs", r.ttfb},
               {"committed", r.client->sent}, {"shielded", !r.target.transportProxy.empty()},
               {"established", r.established}};
    if (r.correlation.inferred)
        entry["match"] = "inferred";
    wiring.event(std::move(entry));
}

void OutputRelay::span(const Job &r, Tick ms, const std::string &error) const {
    if (!wiring.span)
        return;
    ms = std::max<Tick>(0, ms);
    // Credentials in a proxy URL must never reach a span: keep scheme and host only.
    std::string proxy = r.target.proxy;
    if (const auto scheme = proxy.find("://"), at = proxy.rfind('@');
        scheme != std::string::npos && at != std::string::npos)
        proxy.erase(scheme + 3, at - scheme - 2);
    wiring.span(Span{r.correlation.trace, "output", "forward", error.empty() ? "ok" : "error", safeError(error),
                     r.target.fleet, r.target.provider, proxy, r.correlation.inferred ? "inferred" : "",
                     epoch() - ms, ms, 1}
                    .json());
}

J OutputRelay::stats(Tick t) {
    return {{"active", jobs.size()}, {"limit", wiring.limit}, {"rate", metrics.rate(t)},
            {"totals", {{"received", metrics.received}, {"accepted", metrics.accepted},
                        {"rejected", metrics.rejected}, {"attempts", metrics.attempts}, {"ok", metrics.ok},
                        {"failed", metrics.failed - metrics.rejected}, {"cancelled", metrics.cancelled},
                        {"transportErrors", metrics.transportErrors},
                        {"responseErrors", metrics.responseErrors}}},
            {"statuses", metrics.statuses}, {"latency", latencyJson(metrics.latency)},
            {"errors", metrics.errors.json()}, {"rejections", metrics.rejections.json()}};
}
} // namespace anydrip
