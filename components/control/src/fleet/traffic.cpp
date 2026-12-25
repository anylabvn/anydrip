#include "anydrip/control/reconciler.hpp"

namespace anydrip {
namespace {
constexpr Tick msPerSecond = 1000;
}

Member *Reconciler::memberById(const std::string &memberId, FleetState **owner) {
    for (auto &[_, state] : fleets)
        for (auto &member : state.members)
            if (member.id == memberId) {
                if (owner)
                    *owner = &state;
                return &member;
            }
    return nullptr;
}

MemberRef Reconciler::find(const std::string &memberId) const {
    for (const auto &[_, state] : fleets)
        for (const auto &member : state.members)
            if (member.id == memberId && !member.retiring && !state.removing)
                return {&state, &member};
    return {};
}

std::vector<std::string> Reconciler::routes(const std::string &memberId) const {
    const auto ref = find(memberId);
    return ref ? routesFor(fleets, *ref.fleet, *ref.member, views) : std::vector<std::string>{};
}

bool Reconciler::stopped(const std::string &memberId) const {
    const auto ref = find(memberId);
    return ref && !ref.member->failure.empty() &&
           ref.fleet->fleet.recovery(config.defaults).onFailure == "stop";
}

// Per-request modes only remember what they last used, for display.
void Reconciler::used(const std::string &memberId, const std::string &proxy) {
    FleetState *state = nullptr;
    auto *member = memberById(memberId, &state);
    if (!member || !state->fleet.perRequest() || member->proxy == proxy)
        return;
    member->proxy = proxy;
    persist(*state);
}

void Reconciler::blocked(const std::string &memberId) {
    if (memberById(memberId))
        hooks.log("fleet", "request_blocked", {{"provider", memberId}, {"level", "warn"}});
}

void Reconciler::outcome(const std::string &memberId, const OutputOutcome &result) {
    FleetState *state = nullptr;
    auto *member = memberById(memberId, &state);
    if (!member)
        return;
    if (takeProof(*state, *member, result))
        return;
    const auto recovery = state->fleet.recovery(config.defaults);
    const auto before = member->health.circuit;
    const auto effect = applyOutcome(member->health, result, recovery, epoch());
    if (effect == HealthEffect::Ignored && before == member->health.circuit)
        return;
    if (effect == HealthEffect::Success && !result.proxy.empty())
        supply.trafficSuccess(result.proxy);
    if (effect == HealthEffect::ProxyFailure)
        routeFailed(memberId, result.proxy);
    if (effect == HealthEffect::Success) {
        auto &samples = latencies[memberId];
        samples.push_back(result.ms);
        while (int(samples.size()) > config.latencySamples)
            samples.pop_front();
    }
    localDue |= effect == HealthEffect::ProviderFailure || effect == HealthEffect::Success;
    if (before != member->health.circuit) {
        hooks.log("fleet", "member_" + member->health.circuit,
                  {{"fleet", state->fleet.id}, {"provider", memberId}, {"cause", member->health.cause},
                   {"status", result.status}, {"level", "error"}});
        localDue = true;
    }
    persist(*state);
}

void Reconciler::routeFailed(const std::string &memberId, const std::string &proxy) {
    FleetState *state = nullptr;
    if (proxy.empty() || !memberById(memberId, &state))
        return;
    const auto recovery = state->fleet.recovery(config.defaults);
    supply.trafficFailure(proxy, recovery.proxyFailures, recovery.proxyPauseSec * msPerSecond);
}

// Returns true when the member is gone because of what this call showed.
bool Reconciler::takeProof(FleetState &state, Member &member, const OutputOutcome &result) {
    // A call the app itself turned away says nothing; a missing route does.
    if (member.verified || result.cancelled ||
        (raisedLocally(result.error) && result.error != "proxy_unavailable"))
        return false;
    const auto proof = judgeProof(result);
    if (proof == Proof::Proven) {
        member.verified = true;
        persist(state);
        localDue = remoteDue = true;
        backoff = nextRemote = 0;
    } else if (proof == Proof::Unreachable && member.standby) {
        supply.recheck(member.proxy);
        hooks.log("fleet", "successor_unreachable",
                  {{"fleet", state.fleet.id}, {"provider", member.id}, {"proxy", member.proxy},
                   {"error", result.error}, {"level", "warn"}});
        discardSuccessor(state, member.id, epoch());
        persist(state);
        localDue = remoteDue = true;
        return true;
    }
    return false;
}

void Reconciler::routeReady(const std::string &proxy) { supply.trafficSuccess(proxy); }
} // namespace anydrip
