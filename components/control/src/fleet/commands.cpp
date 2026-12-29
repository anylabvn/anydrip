#include "anydrip/control/reconciler.hpp"
#include "anydrip/network/telemetry.hpp"

namespace anydrip {
namespace {
constexpr auto fleetRow = "fleet:";
}

void Reconciler::persist(const FleetState &state) { db.put(fleetRow + state.fleet.id, state.json()); }

FleetState &Reconciler::required(const std::string &id) {
    const auto found = fleets.find(id);
    if (found == fleets.end())
        throw ApiError("unknown_fleet", "Không tìm thấy nhóm provider.", "id");
    return found->second;
}

void Reconciler::changedByUser(FleetState &state) {
    ++state.revision;
    syncMembers(state);
    persist(state);
    readyFleets.clear(); // the next observe decides which resources are in sync again
    backoff = nextRemote = 0;
    chained = 0;
    localDue = remoteDue = true;
    supply.retryNow();
    local();
}

J Reconciler::list() const {
    J rows = J::array();
    for (const auto &[_, state] : fleets)
        rows.push_back(status(state));
    return {{"fleets", rows}};
}

J Reconciler::save(const J &body) {
    if (!body.is_object())
        throw ApiError("invalid_fleet", "Thiếu nội dung nhóm provider.", "fleet");
    const auto id = str(body, "id");
    const auto found = fleets.find(id);
    J merged = body;
    if (found != fleets.end()) {
        if (found->second.removing)
            throw ApiError("fleet_removing", "Nhóm provider đang được xoá.", "id");
        merged = found->second.fleet.json();
        merged.merge_patch(body);
    }
    const Fleet fleet = parseFleet(merged, config.defaults);
    std::vector<const Fleet *> others;
    for (const auto &[_, state] : fleets)
        if (!state.removing)
            others.push_back(&state.fleet);
    checkAgainst(fleet, others);
    checkUpstream(fleet, config.routerUrl, bridgeBase, config.inputUrl);
    auto &state = fleets[fleet.id];
    if (state.credential.empty())
        state.credential = newRelayCredential();
    const Fleet &old = state.fleet;
    if (std::tie(old.kind, old.baseUrl, old.keyEnv, old.clientHeader, old.machineHeader, old.proxyMode,
                 old.userAgent) !=
        std::tie(fleet.kind, fleet.baseUrl, fleet.keyEnv, fleet.clientHeader, fleet.machineHeader, fleet.proxyMode,
                 fleet.userAgent))
        for (auto &member : state.members) {
            member.verified = false;
            verifyAfter.erase(member.id); // prove the new destination right away
        }
    state.fleet = fleet;
    changedByUser(state);
    hooks.log("fleet", "saved", {{"fleet", fleet.id}, {"count", fleet.count}, {"level", "info"}});
    return {{"fleet", status(state)}};
}

J Reconciler::remove(const std::string &id) {
    auto &state = required(id);
    state.removing = true;
    changedByUser(state);
    hooks.log("fleet", "removing", {{"fleet", id}, {"level", "info"}});
    return {{"fleet", status(state)}};
}

J Reconciler::setEnabled(const std::string &id, bool enabled) {
    auto &state = required(id);
    if (state.removing)
        throw ApiError("fleet_removing", "Nhóm provider đang được xoá.", "id");
    state.fleet.enabled = enabled;
    changedByUser(state);
    hooks.log("fleet", enabled ? "resumed" : "paused", {{"fleet", id}, {"level", "info"}});
    return {{"fleet", status(state)}};
}

J Reconciler::retry(const std::string &id) {
    auto &state = required(id);
    for (auto &member : state.members) {
        retryHealth(member.health);
        member.failure.clear();
        member.avoid.clear();
        member.verified = false; // prove the member again with a real call before it serves
        writeErrors.erase(member.id);
        verifyAfter.erase(member.id);
        probesInFlight.erase(member.id);
    }
    writeErrors.erase(id);
    verifyAfter.erase(id);
    state.windowFrom = epoch();
    routerError.clear();
    changedByUser(state);
    hooks.log("fleet", "retried", {{"fleet", id}, {"level", "info"}});
    return {{"fleet", status(state)}};
}

void Reconciler::adopt(FleetState state) {
    if (state.credential.empty())
        state.credential = newRelayCredential();
    syncMembers(state);
    persist(state);
    fleets[state.fleet.id] = std::move(state);
    memberKeys.clear();
    fleetAuthorities.clear();
    rebuildMemberIndex();
}

StatusFacts Reconciler::facts(const FleetState &state) const {
    StatusFacts f;
    for (const auto &member : state.members) {
        if (state.fleet.noAuth() || !key(member.id).empty())
            f.keyPresent.insert(member.id);
    }
    f.routable = routable;
    f.recovery = state.fleet.recovery(config.defaults);
    f.provisioned = provisioned;
    f.foreign = foreign;
    f.routerStatus = routerStatus;
    f.routerError = routerError;
    f.probeConfigured = supply.probeConfigured();
    f.hasSources = supply.hasSources();
    f.hasCandidates = supply.hasCandidates();
    f.admission = supply.admission();
    f.providerBaseUrl = bridgeBase + "/" + state.fleet.id + "/v1";
    f.nextAttemptAt = backoff && nextRemote > now() ? epoch() + nextRemote - now() : 0;
    return f;
}

J Reconciler::status(const FleetState &state) const {
    J result = fleetStatus(state, facts(state), epoch());
    auto p95 = [](const std::deque<Tick> &samples) {
        std::vector<Tick> sorted(samples.begin(), samples.end());
        std::sort(sorted.begin(), sorted.end());
        return sorted[(sorted.size() * 95 - 1) / 100];
    };
    for (auto &member : result["members"]) {
        const auto id = str(member, "id");
        if (const auto samples = latencies.find(id); samples != latencies.end() && !samples->second.empty())
            member["p95Ms"] = p95(samples->second);
        if (const auto found = memberFailovers.find(id); found != memberFailovers.end())
            member["failovers"] = found->second;
        if (const auto samples = ttfbSamples.find(id); samples != ttfbSamples.end() && !samples->second.empty())
            member["ttfbP95Ms"] = p95(samples->second);
    }
    const auto found = traffic.find(state.fleet.id);
    const FleetTraffic empty;
    const auto &t = found == traffic.end() ? empty : found->second;
    result["traffic"] = {{"requests", t.requests}, {"ok", t.ok}, {"failed", t.failed},
                         {"failovers", t.failovers}, {"switches", t.switches},
                         {"failover", latencyJson(t.failover)}, {"ttfb", latencyJson(t.ttfb)}};
    return result;
}

J Reconciler::summaries() const {
    J rows = J::array();
    for (const auto &[_, state] : fleets) {
        const J full = status(state);
        J row = J::object();
        for (auto key : {"id", "name", "enabled", "phase", "ready", "desired", "reason", "nextAttemptAt",
                         "traffic"})
            row[key] = full[key];
        rows.push_back(std::move(row));
    }
    return rows;
}

J Reconciler::problems() const {
    J rows = J::array();
    for (const auto &[id, state] : fleets) {
        const J full = status(state);
        const J &reason = full["reason"];
        const auto phase = str(full, "phase");
        if (!reason.is_object() || phase == "paused" || (phase != "blocked" && phase != "degraded"))
            continue;
        rows.push_back({{"key", "fleet:" + id + ":" + str(reason, "code")},
                        {"severity", phase == "blocked" ? "error" : "warn"},
                        {"area", "fleet"},
                        {"fleet", id},
                        {"message", state.fleet.name + ": " + str(reason, "message")},
                        {"action", str(reason, "action")}});
    }
    return rows;
}

J Reconciler::routerFacts() const {
    return {{"reachable", observed && routerStatus != 0},
            {"authenticated", observed && routerStatus != 0 && routerStatus != 401 && routerStatus != 403},
            {"error", routerError}};
}
} // namespace anydrip
