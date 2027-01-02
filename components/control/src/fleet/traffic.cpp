#include "anydrip/control/reconciler.hpp"
#include "anydrip/proxy/state.hpp"

namespace anydrip {
namespace {
constexpr Tick msPerSecond = 1000;
constexpr Tick dayMs = 86400000, hourMs = 3600000;
}

void Reconciler::rebuildMemberIndex() {
    memberIndex.clear();
    std::size_t count = 0;
    for (const auto &[_, state] : fleets)
        count += state.members.size();
    memberIndex.reserve(count);
    for (auto &[_, state] : fleets)
        for (auto &member : state.members)
            memberIndex.try_emplace(member.id, &state, &member);
}

Member *Reconciler::memberById(const std::string &memberId, FleetState **owner) {
    const auto found = memberIndex.find(memberId);
    if (found == memberIndex.end())
        return nullptr;
    if (owner)
        *owner = found->second.first;
    return found->second.second;
}

MemberRef Reconciler::find(const std::string &memberId) const {
    const auto found = memberIndex.find(memberId);
    if (found == memberIndex.end())
        return {};
    const auto &[state, member] = found->second;
    if (member->retiring || state->removing)
        return {};
    return {state, member};
}

const FleetState *Reconciler::fleet(const std::string &fleetId) const {
    const auto found = fleets.find(fleetId);
    return found == fleets.end() ? nullptr : &found->second;
}

const std::vector<std::string> &Reconciler::routes(const std::string &memberId) const {
    static const std::vector<std::string> none;
    const auto found = routeCache.find(memberId);
    return found == routeCache.end() ? none : found->second;
}

const std::string &Reconciler::key(const std::string &memberId) const {
    if (const auto found = memberKeys.find(memberId); found != memberKeys.end())
        return found->second;
    static const std::string none;
    const auto ref = find(memberId);
    if (!ref)
        return none;
    return memberKeys.emplace(memberId, env(memberKeyEnv(ref.fleet->fleet, ref.member->index).c_str())).first->second;
}

const std::string &Reconciler::authority(const std::string &fleetId) const {
    if (const auto found = fleetAuthorities.find(fleetId); found != fleetAuthorities.end())
        return found->second;
    static const std::string none;
    const auto *state = fleet(fleetId);
    if (!state)
        return none;
    return fleetAuthorities.emplace(fleetId, upstreamAuthority(state->fleet.baseUrl)).first->second;
}

double Reconciler::latency(const std::string &memberId) const {
    const auto found = latencies.find(memberId);
    if (found == latencies.end() || found->second.empty())
        return 0;
    Tick sum = 0;
    for (const auto sample : found->second)
        sum += sample;
    return double(sum) / double(found->second.size());
}

bool Reconciler::stopped(const std::string &memberId) const {
    const auto ref = find(memberId);
    return ref && !ref.member->failure.empty() &&
           ref.fleet->fleet.recovery(config.defaults).onFailure == "stop";
}

// Per-request modes only remember what they last used, for display. The write is batched into
// the next local pass: one save per fleet per second, not one per request.
void Reconciler::used(const std::string &memberId, const std::string &proxy) {
    FleetState *state = nullptr;
    auto *member = memberById(memberId, &state);
    if (!member || !state->fleet.perRequest() || member->proxy == proxy)
        return;
    member->proxy = proxy;
    usedDirty.insert(state->fleet.id);
}

void Reconciler::blocked(const std::string &memberId) {
    if (memberById(memberId))
        hooks.log("fleet", "request_blocked", {{"provider", memberId}, {"level", "warn"}});
}

bool Reconciler::budgetExhausted(const std::string &memberId) const {
    if (config.dailyBudget <= 0 && config.hourlyBudget <= 0)
        return false;
    const auto found = budgets.find(memberId);
    if (found == budgets.end())
        return false;
    const Tick at = epoch();
    const auto &budget = found->second;
    if (budget.day != at / dayMs)
        return false; // the UTC day turned over: the free quota refilled
    if (config.dailyBudget > 0 &&
        budget.used >= std::max(1, config.dailyBudget - config.budgetReserve))
        return true;
    if (config.hourlyBudget > 0) {
        int last = 0;
        for (auto it = budget.recent.rbegin(); it != budget.recent.rend() && at - *it < hourMs; ++it)
            ++last;
        if (last >= config.hourlyBudget)
            return true;
    }
    return false;
}

void Reconciler::chargeMember(const std::string &memberId, Tick at) {
    auto &budget = budgets[memberId];
    const Tick day = at / dayMs;
    if (budget.day != day) {
        budget.day = day;
        budget.used = 0;
    }
    ++budget.used; // one call is one request: a cache hit costs the same quota
    budget.recent.push_back(at);
    while (!budget.recent.empty() && at - budget.recent.front() >= hourMs)
        budget.recent.pop_front();
}

bool Reconciler::noteQuotaRefusal(const std::string &fleetId, const std::string &memberId) {
    const Tick at = epoch();
    auto &log = quotaRefusals[fleetId];
    log.emplace_back(at, memberId);
    while (!log.empty() && at - log.front().first > config.stormWindowMs)
        log.pop_front();
    std::set<std::string> exits;
    for (const auto &entry : log)
        exits.insert(entry.second);
    int active = 0;
    if (const auto *state = fleet(fleetId))
        for (const auto &member : state->members)
            if (member.active() && !member.standby && !member.retiring)
                ++active;
    const bool storm = int(exits.size()) >= config.stormMinExits && active > 0 &&
                       100 * int(exits.size()) >= config.stormPercent * active;
    if (storm && gateSuspectUntil <= at) {
        gateSuspectUntil = at + config.stormWindowMs;
        hooks.log("fleet", "provider_gate_suspect",
                  {{"fleet", fleetId}, {"exits", int(exits.size())}, {"active", active}, {"level", "warn"}});
    }
    return gateSuspectUntil > at;
}

void Reconciler::outcome(const std::string &memberId, const OutputOutcome &result) {
    if (result.probe)
        probesInFlight.erase(memberId);
    FleetState *owner = nullptr;
    memberById(memberId, &owner);
    const auto fleetId = result.fleet.empty() && owner ? owner->fleet.id : result.fleet;
    auto &counts = traffic[fleetId];
    ++counts.requests;
    const bool success = !result.cancelled && result.error.empty() && result.status >= 200 && result.status < 400;
    if (success)
        ++counts.ok;
    else
        ++counts.failed;
    if (!result.cancelled && result.ttfbMs > 0) {
        counts.ttfb.record(result.ttfbMs);
        if (success) {
            auto &samples = ttfbSamples[memberId];
            samples.push_back(result.ttfbMs);
            while (int(samples.size()) > config.latencySamples)
                samples.pop_front();
        }
    }
    if (result.tries.size() > 1) {
        ++counts.failovers;
        counts.failover.record(std::max<Tick>(0, result.ms - result.tries.back().ms));
    }
    // Every failed attempt before the final one is blamed on the member that owned it.
    for (std::size_t i = 0; i + 1 < result.tries.size(); ++i) {
        const auto &attempt = result.tries[i];
        if (!attempt.member.empty()) {
            if (attempt.error != "invalid_candidate")
                ++counts.switches;
            ++memberFailovers[attempt.member];
        }
        if (attempt.member.empty() || attempt.member == memberId)
            continue;
        OutputOutcome failed;
        failed.member = attempt.member;
        failed.proxy = attempt.proxy;
        failed.error = attempt.error;
        failed.status = attempt.status;
        failed.ms = attempt.ms;
        failed.retryAfterMs = attempt.retryAfterMs;
        failed.shielded = attempt.shielded;
        failed.established = attempt.established;
        failed.proxyFailure = attempt.proxyFailure;
        blame(attempt.member, failed);
    }
    blame(memberId, result);
    if (urgent) {
        urgent = false;
        kick();
    }
}

void Reconciler::blame(const std::string &memberId, const OutputOutcome &result) {
    FleetState *state = nullptr;
    auto *member = memberById(memberId, &state);
    if (!member)
        return;
    if (takeProof(*state, *member, result)) {
        urgent = true;
        return;
    }
    const auto recovery = state->fleet.recovery(config.defaults);
    chargeMember(memberId, epoch());
    // A quota refusal is only the exit's own verdict while the rest of the pool still answers.
    // Many different exits refused in the same short window mean the service refuses the request
    // shape (the client gate), so the exits are not marked and the operator is told once.
    if ((result.status == 429 || result.error == "quota") && !result.cancelled &&
        noteQuotaRefusal(state->fleet.id, memberId))
        return;
    const auto before = member->health.circuit;
    const auto beforeRequests = member->health.requests;
    const auto beforeFailures = member->health.failures;
    const auto effect = applyOutcome(member->health, result, recovery, epoch());
    if (effect == HealthEffect::Ignored && before == member->health.circuit) {
        if (member->health.requests != beforeRequests || member->health.failures != beforeFailures)
            dirtyPersist.insert(state->fleet.id);
        return;
    }
    if (before != member->health.circuit)
        urgent = true;
    if (effect == HealthEffect::Success && !result.proxy.empty())
        supply.trafficSuccess(result.proxy);
    if (effect == HealthEffect::ProxyFailure)
        routeFailed(memberId, result.proxy);
    // A 429 is the service's verdict on this exit address: take the proxy out of the pool until
    // the wait ends so the next member is not bound to the same exhausted address. The free tier
    // refills at UTC midnight and its Retry-After is jittered, so the wait always reaches it.
    if (effect == HealthEffect::RateLimited && !result.proxy.empty())
        supply.trafficFailure(result.proxy, 1,
                              std::max<Tick>({recovery.rateLimitWaitSec * msPerSecond, result.retryAfterMs,
                                              msUntilUtcMidnight(epoch())}));
    if (effect == HealthEffect::Success) {
        auto &samples = latencies[memberId];
        // On a failover, the final member's own attempt is the latency that belongs to it.
        const Tick sample = !result.tries.empty() && result.tries.back().member == memberId
                                ? result.tries.back().ms
                                : result.ms;
        samples.push_back(sample);
        while (int(samples.size()) > config.latencySamples)
            samples.pop_front();
    }
    // Ordinary success only updates counters and latency samples; the next scheduled local pass
    // persists them. Only a health transition needs an immediate pass.
    localDue |= effect == HealthEffect::ProviderFailure || effect == HealthEffect::Paused ||
                effect == HealthEffect::RateLimited;
    if (before != member->health.circuit) {
        hooks.log("fleet", "member_" + member->health.circuit,
                  {{"fleet", state->fleet.id}, {"provider", memberId}, {"cause", member->health.cause},
                   {"status", result.status}, {"level", "error"}});
        localDue = true;
    }
    // Only a circuit change is worth a synchronous write; counters reach the store in the next
    // local pass, so a burst of failures cannot block the control thread on one save per request.
    if (before != member->health.circuit)
        persist(*state);
    else
        dirtyPersist.insert(state->fleet.id);
}

void Reconciler::routeFailed(const std::string &memberId, const std::string &proxy) {
    if (proxy.empty())
        return;
    FleetState *state = nullptr;
    memberById(memberId, &state);
    const auto recovery = state ? state->fleet.recovery(config.defaults) : config.defaults.recovery;
    supply.trafficFailure(proxy, recovery.proxyFailures, recovery.proxyPauseSec * msPerSecond);
}

// Returns true when the member is gone because of what this call showed.
bool Reconciler::takeProof(FleetState &state, Member &member, const OutputOutcome &result) {
    // A probe that never ran (local rejection, cooling proxy, open route circuit, timeout) proves
    // nothing about the provider: try again soon instead of resting the full pause. Only shorten
    // an existing wait; a client failure must never postpone the next probe.
    auto retrySoon = [&] {
        probesInFlight.erase(member.id);
        const auto pause = state.fleet.recovery(config.defaults).providerPauseSec * msPerSecond;
        const auto retry = std::min<Tick>(pause, std::max<Tick>(config.backoffMs, 2 * msPerSecond));
        const auto next = now() + retry;
        if (const auto it = verifyAfter.find(member.id); it != verifyAfter.end() && it->second > next)
            it->second = next;
    };
    if (member.verified || result.cancelled)
        return false;
    // A call the app itself turned away says nothing; a missing route does.
    if (raisedLocally(result.error) && result.error != "proxy_unavailable") {
        retrySoon();
        return false;
    }
    const auto proof = judgeProof(result);
    if (proof == Proof::Proven) {
        member.verified = true;
        localDue = remoteDue = true;
        backoff = nextRemote = 0;
        // The probe only runs once the fleet's resources are in sync, so a proven successor can
        // take the old member's place without waiting for another observe/plan round trip.
        if (member.standby && readyFleets.contains(state.fleet.id))
            promoteReady(state, readyFleets);
        urgent = true; // the successor can be swapped in now, without waiting for the pulse
        persist(state);
    } else if (proof == Proof::Unreachable && member.standby) {
        supply.recheck(member.proxy);
        hooks.log("fleet", "successor_unreachable",
                  {{"fleet", state.fleet.id}, {"provider", member.id}, {"proxy", member.proxy},
                   {"error", result.error}, {"level", "warn"}});
        discardSuccessor(state, member.id, epoch());
        persist(state);
        localDue = remoteDue = true;
        return true;
    } else if (proof == Proof::Unreachable && !member.verified) {
        retrySoon();
    }
    return false;
}

void Reconciler::routeReady(const std::string &proxy) { supply.trafficSuccess(proxy); }
} // namespace anydrip
