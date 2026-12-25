#pragma once
#include "anydrip/control/guarded.hpp"
// In-memory 9Router and the helpers the control-plane tests share.
#include "anydrip/control/fleet/binding.hpp"
#include "anydrip/control/fleet/health.hpp"
#include "anydrip/control/fleet/planner.hpp"
#include "anydrip/control/fleet/status.hpp"
#include "anydrip/core/settings.hpp"
#include "check.hpp"

using namespace anydrip;

namespace {
using Kind = RouterAction::Kind;
const std::string bridge = "http://127.0.0.1:1/bridge";

FleetDefaults defaults() { return FleetDefaults::from(Settings::defaults()); }

J fleetBody(int count, const std::string &mode = "exclusive") {
    return {{"id", "f1"},
            {"name", "Lab"},
            {"count", count},
            {"combo", {{"name", "lab-combo"}}},
            {"upstream", {{"baseUrl", "http://127.0.0.1:9/v1"}, {"keyEnv", "ANYDRIP_KEY_LAB"},
                          {"models", J::array({"m1"})}}},
            {"proxy", {{"mode", mode}}}};
}

// In-memory stand-in for the observable state of 9Router.
struct Router9 {
    RouterSnapshot state;
    int serial = 0;

    static void update(J &rows, const std::string &id, const J &body) {
        for (auto &row : rows)
            if (row["id"] == id)
                row.update(body);
    }
    static void erase(J &rows, const std::string &id) {
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (rows[i]["id"] == id) {
                rows.erase(i);
                return;
            }
    }
    void create(J &rows, J body) {
        body["id"] = "r" + std::to_string(++serial);
        rows.push_back(std::move(body));
    }
    void apply(const RouterAction &action) {
        const J &body = action.body;
        switch (action.kind) {
        case Kind::CreateNode: create(state.nodes, body); break;
        case Kind::UpdateNode: update(state.nodes, action.id, body); break;
        case Kind::CreateConnection: create(state.connections, body); break;
        case Kind::UpdateConnection: update(state.connections, action.id, body); break;
        case Kind::DeleteConnection: erase(state.connections, action.id); break;
        case Kind::DeleteNode: erase(state.nodes, action.id); break;
        case Kind::CreateCombo: create(state.combos, body); break;
        case Kind::UpdateCombo: update(state.combos, action.id, body); break;
        case Kind::DeleteCombo: erase(state.combos, action.id); break;
        case Kind::SetStrategy:
            if (body.contains("value"))
                state.strategies[action.owner]["fallbackStrategy"] = body["value"];
            else if (body.value("dropEntry", false))
                state.strategies.erase(action.owner);
            else
                state.strategies[action.owner].erase("fallbackStrategy");
            break;
        }
    }
};

struct World {
    Fleets fleets;
    Ledgers ledgers;
    Router9 router;
    std::set<std::string> noKey;

    FleetState &add(int count, const std::string &mode = "exclusive") {
        auto &state = fleets["f1"];
        state.fleet = parseFleet(fleetBody(count, mode), defaults());
        syncMembers(state);
        return state;
    }
    // One observe -> plan step, with the bookkeeping the executor does.
    RemotePlan plan() {
        PlanInput input{fleets, router.state, bridge, {}, {}, {}, {}};
        for (const auto &[_, state] : fleets)
            for (const auto &member : state.members) {
                if (!noKey.contains(member.id))
                    input.keyPresent.insert(member.id);
                if (state.fleet.direct() || !member.proxy.empty())
                    input.routable.insert(member.id);
            }
        auto result = planRemote(input, ledgers);
        for (auto &[_, state] : fleets) {
            for (auto &member : state.members)
                if (const auto seen = result.observed.find(member.id); seen != result.observed.end())
                    std::tie(member.nodeId, member.connectionId) = seen->second;
            std::erase_if(state.members,
                          [&](const Member &m) { return m.retiring && result.removed.contains(m.id); });
        }
        for (const auto &name : result.releasedCombos)
            ledgers.erase(name);
        return result;
    }
    // Stands for the probe call: the AI service answered each settled member.
    void verify(const std::set<std::string> &ready) {
        for (auto &[_, state] : fleets)
            for (auto &member : state.members)
                if (ready.contains(member.id))
                    member.verified = true;
    }
    // Returns the number of actions executed until nothing is left to do.
    int converge() {
        int total = 0;
        for (int pass = 0; pass < 12; ++pass) {
            const auto result = plan();
            if (result.actions.empty()) {
                verify(result.ready);
                return total;
            }
            for (const auto &action : result.actions)
                router.apply(action);
            total += int(result.actions.size());
        }
        CHECK(!"planner did not converge");
        return total;
    }
    J combo() {
        for (const auto &row : router.state.combos)
            if (row["name"] == "lab-combo")
                return row["models"];
        return J::array();
    }
};

std::vector<ProxyView> proxies(int count) {
    std::vector<ProxyView> result;
    for (int i = 1; i <= count; ++i)
        result.push_back({"http://10.0.0." + std::to_string(i) + ":80", "http", ProxyState::Usable, ""});
    return result;
}

std::set<std::string> bound(const FleetState &state) {
    std::set<std::string> result;
    for (const auto &member : state.members)
        if (!member.proxy.empty())
            result.insert(member.proxy);
    return result;
}

OutputOutcome answered(int status, const std::string &error = "", Tick retryAfterMs = 0) {
    OutputOutcome outcome;
    outcome.status = status;
    outcome.error = error;
    outcome.retryAfterMs = retryAfterMs;
    outcome.proxy = "http://10.0.0.1:80";
    outcome.established = true;
    return outcome;
}
} // namespace
