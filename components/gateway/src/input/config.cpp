#include "config.hpp"
#include "anydrip/core/settings.hpp"

namespace anydrip {
InputConfig InputConfig::from(const Settings &s) {
    auto kib = [&](const char *key) { return std::size_t(s.integer(key)) * 1024; };
    InputConfig c;
    c.global = {s.integer("input.maxActive"), s.integer("input.maxPerSecond"), s.integer("input.maxPerMinute"),
                s.integer("input.minGapMs")};
    for (const auto &[scope, rule] : s.json("input.rules").items())
        c.rules[scope] = {rule.value("active", 0), rule.value("rps", 0), rule.value("rpm", 0), rule.value("gapMs", 0)};
    for (const auto &[name, value] : s.json("input.providerAliases").items())
        c.aliases[name] = value.get<std::string>();
    for (const auto &[name, value] : s.json("input.providerGroups").items())
        c.groups[name] = value.get<std::string>();
    for (const auto &[name, value] : s.json("input.clientPriority").items())
        c.priority[name] = value.get<int>();
    c.queueSize = std::size_t(s.integer("input.queueSize"));
    c.queueWaitMs = s.integer("input.queueWaitMs");
    c.deadlineMs = s.integer("input.deadlineMs");
    c.agingMs = s.integer("input.agingMs");
    c.graceMs = s.integer("system.shutdownGraceMs");
    c.shedAfterMs = s.integer("input.shedAfterMs");
    c.preemptOnFull = s.flag("input.preemptOnFull");
    c.connectMs = s.integer("router.connectMs");
    c.timeoutMs = s.integer("router.timeoutMs");
    c.retries = s.integer("router.retries");
    c.retryDelayMs = s.integer("router.retryDelayMs");
    c.retryPerMinute = s.integer("router.retryPerMinute");
    c.breakerFailures = s.integer("router.breakerFailures");
    c.breakerPauseMs = s.integer("router.breakerPauseMs");
    c.breakerMaxPauseMs = s.integer("router.breakerMaxPauseMs");
    c.viaProxy = s.text("router.viaProxy");
    c.listed = s.integer("system.recentItems");
    const auto mode = s.text("input.streamMode");
    c.mode = mode == "passthrough" ? StreamMode::Passthrough
             : mode == "initial"   ? StreamMode::Initial
             : mode == "full"      ? StreamMode::Full
                                   : StreamMode::Adaptive;
    c.responseBytes = kib("input.responseBufferKiB");
    c.initialBytes = kib("input.initialBufferKiB");
    c.backlogBytes = kib("input.clientBacklogKiB");
    c.eventBytes = kib("input.maxEventKiB");
    return c;
}
} // namespace anydrip
