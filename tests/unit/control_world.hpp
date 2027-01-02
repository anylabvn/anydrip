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
        case Kind::CreateProxyPool: create(state.proxyPools, body); break;
        case Kind::UpdateProxyPool: update(state.proxyPools, action.id, body); break;
        case Kind::DeleteProxyPool: erase(state.proxyPools, action.id); break;
        case Kind::UpdateSettings:
            for (auto it = body.begin(); it != body.end(); ++it)
                state.settings[it.key()] = it.value();
            break;
        }
    }
};

struct World {
    Fleets fleets;
    Router9 router;
    std::set<std::string> noKey;

    FleetState &add(int count, const std::string &mode = "exclusive") {
        auto &state = fleets["f1"];
        state.fleet = parseFleet(fleetBody(count, mode), defaults());
        state.credential = newRelayCredential();
        syncMembers(state);
        return state;
    }
    // One observe -> plan step, with the bookkeeping the executor does.
    RemotePlan plan() {
        PlanInput input{fleets, router.state, bridge, {}, {}, {}};
        for (const auto &[id, state] : fleets) {
            bool key = false, open = false;
            for (const auto &member : state.members) {
                if (!member.active())
                    continue;
                key |= !noKey.contains(member.id);
                open |= state.fleet.direct() || !member.proxy.empty();
            }
            if (key)
                input.keyPresent.insert(id);
            if (open)
                input.routable.insert(id);
        }
        auto result = planRemote(input);
        for (auto &[id, state] : fleets) {
            if (const auto seen = result.observed.find(id); seen != result.observed.end())
                std::tie(state.nodeId, state.connectionId) = seen->second;
            if (const auto pool = result.proxyPools.find(id); pool != result.proxyPools.end())
                state.proxyPoolId = pool->second;
            std::erase_if(state.members, [](const Member &m) { return m.retiring; });
        }
        return result;
    }
    // Stands for the probe call: the AI service answered the fleet's provider.
    void verify(const std::set<std::string> &ready) {
        for (auto &[id, state] : fleets)
            if (ready.contains(id))
                for (auto &member : state.members)
                    if (!member.retiring)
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
};

std::vector<ProxyView> proxies(int count) {
    std::vector<ProxyView> result;
    for (int i = 1; i <= count; ++i)
        result.push_back({"http://10.0.0." + std::to_string(i) + ":80", "http", {}, false, 0,
                          ProxyState::Usable, ""});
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
