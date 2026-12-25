#include "anydrip/control/reconciler.hpp"

namespace anydrip {
namespace {
constexpr auto fleetRow = "fleet:";
constexpr auto ledgerRow = "fleetLedgers";
}

void Reconciler::persist(const FleetState &state) { db.put(fleetRow + state.fleet.id, state.json()); }

void Reconciler::persistLedgers() {
    J all = J::object();
    for (const auto &[name, ledger] : ledgers)
        all[name] = ledger.json();
    db.put(ledgerRow, all);
}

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
    auto &state = fleets[fleet.id];
    const Fleet &old = state.fleet;
    if (std::tie(old.kind, old.baseUrl, old.keyEnv, old.clientHeader, old.machineHeader) !=
        std::tie(fleet.kind, fleet.baseUrl, fleet.keyEnv, fleet.clientHeader, fleet.machineHeader))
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
        writeErrors.erase(member.id);
        verifyAfter.erase(member.id);
    }
    state.windowFrom = epoch();
    routerError.clear();
    changedByUser(state);
    hooks.log("fleet", "retried", {{"fleet", id}, {"level", "info"}});
    return {{"fleet", status(state)}};
}

void Reconciler::adopt(FleetState state) {
    syncMembers(state);
    persist(state);
    fleets[state.fleet.id] = std::move(state);
}

// Ownership of combo entries and the strategy to give back, from the previous journal.
void Reconciler::adoptCombos(const J &journal, const std::set<std::string> &memberIds) {
    for (const auto &[name, entry] : journal.items()) {
        ComboLedger ledger;
        for (auto key : {"models", "pendingModels"})
            for (const auto &ref : entry.value(key, J::array())) {
                const auto text = ref.is_string() ? ref.get<std::string>() : "";
                const auto prefix = text.substr(0, text.find('/'));
                if (prefix.starts_with("ad-") && memberIds.contains(prefix.substr(3)))
                    ledger.prefixes.insert(prefix);
            }
        if (const J original = entry.value("strategyOriginal", J()); original.is_object()) {
            ledger.strategyOwned = true;
            ledger.hadEntry = entry.value("strategyOriginalEntry", false);
            ledger.hadValue = original.value("present", false);
            ledger.originalValue = original.value("value", J());
            ledger.appliedStrategy = str(entry.value("strategy", J::object()), "value");
        }
        ledgers[name] = std::move(ledger);
    }
    persistLedgers();
}

StatusFacts Reconciler::facts(const FleetState &state) const {
    StatusFacts f;
    for (const auto &member : state.members) {
        if (!env(memberKeyEnv(state.fleet, member.index).c_str()).empty())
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
    f.nextAttemptAt = backoff && nextRemote > now() ? epoch() + nextRemote - now() : 0;
    return f;
}

J Reconciler::status(const FleetState &state) const {
    J result = fleetStatus(state, facts(state), epoch());
    for (auto &member : result["members"]) {
        const auto samples = latencies.find(str(member, "id"));
        if (samples == latencies.end() || samples->second.empty())
            continue;
        std::vector<Tick> sorted(samples->second.begin(), samples->second.end());
        std::sort(sorted.begin(), sorted.end());
        member["p95Ms"] = sorted[(sorted.size() * 95 - 1) / 100];
    }
    return result;
}

J Reconciler::summaries() const {
    J rows = J::array();
    for (const auto &[_, state] : fleets) {
        const J full = status(state);
        J row = J::object();
        for (auto key : {"id", "name", "enabled", "combo", "phase", "ready", "desired", "reason", "nextAttemptAt"})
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
