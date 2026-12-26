#pragma once
// Member lifecycle: replacement of broken members, and what must never trigger it.
#include "control_world.hpp"
#include "anydrip/proxy/endpoint.hpp"

namespace {
// Runs the lifecycle the way the reconciler does: judge, provision, swap, clean up.
void lifecycle(World &w, const std::vector<ProxyView> &supply, const ReplaceFacts &facts) {
    replaceMembers(w.fleets, supply, facts, defaults());
    bindProxies(w.fleets, supply, defaults());
    for (int pass = 0; pass < 8; ++pass) {
        const auto result = w.plan();
        for (const auto &action : result.actions)
            w.router.apply(action);
        w.verify(result.ready);
        for (auto &[_, state] : w.fleets)
            if (!promote(state, result.ready, facts.at))
                continue;
    }
    for (auto &[_, state] : w.fleets)
        syncMembers(state);
    w.converge();
}

void brokenMembersAreReplacedWhole() {
    World w;
    auto &fleet = w.add(3);
    auto supply = proxies(5);
    bindProxies(w.fleets, supply, defaults());
    w.converge();
    const auto old = fleet.members[1];
    const auto kept = fleet.members[0];
    supply[1].state = ProxyState::Cooling;
    lifecycle(w, supply, {{}, {}, epoch()});
    CHECK(fleet.members.size() == 3 && fleet.replacements.size() == 1);
    const auto &next = fleet.members[1];
    CHECK(next.replaces == old.id && !next.standby && next.proxy == supply[3].url);
    CHECK(next.clientId != old.clientId && next.machineId != old.machineId);
    CHECK(fleet.members[0].clientId == kept.clientId && fleet.members[0].proxy == kept.proxy);
    CHECK(fleet.replacements[0]["reason"] == "proxy");
    CHECK(w.router.state.nodes.size() == 1 && w.router.state.connections.size() == 1);
    CHECK(w.router.state.nodes[0]["name"] == "Lab" && w.router.state.nodes[0]["prefix"] == "Lab");
    CHECK(w.router.state.nodes[0]["baseUrl"] == bridge + "/f1/v1");

    // Without a spare proxy the broken member stays listed, but out of rotation.
    supply = {supply[0], supply[2], supply[3]};
    supply[0].state = ProxyState::Quarantine;
    replaceMembers(w.fleets, supply, {{}, {}, epoch()}, defaults());
    CHECK(fleet.members.size() == 3 && fleet.members[0].failure == "proxy");
    CHECK(fleet.members[0].proxy == kept.proxy);
}

void lateErrorsDoNotEndARateLimit() {
    const auto recovery = defaults().recovery;
    MemberHealth health;
    for (int i = 1; i < recovery.replaceAfterFailures; ++i)
        applyOutcome(health, answered(502), recovery, 1000);
    applyOutcome(health, answered(429, "quota", 600'000), recovery, 1000);
    for (int i = 0; i < recovery.replaceAfterFailures; ++i)
        applyOutcome(health, answered(502), recovery, 2000); // calls already in flight
    CHECK(health.cause == "rate_limit" && health.frozen() && health.until == 601'000);
    // The wait resets the trend: late errors never accumulate toward a replacement.
    CHECK(health.consecutive == 0);
    applyOutcome(health, answered(200), recovery, 3000);
    CHECK(health.frozen() && health.until == 601'000); // a late success does not end it either

    MemberHealth auth;
    for (int i = 1; i < recovery.replaceAfterFailures; ++i)
        applyOutcome(auth, answered(500), recovery, 1000);
    applyOutcome(auth, answered(403, "denied"), recovery, 1000);
    CHECK(auth.consecutive == 0 && auth.circuit == "paused");
    applyOutcome(auth, answered(502), recovery, 2000);
    CHECK(auth.consecutive == 0 && auth.circuit == "paused" && auth.cause == "auth");
}

// The reviewer's case: a 429 with a long wait, five late 502s and one healthy peer.
void aRateLimitSurvivesLateResults() {
    World w;
    auto &fleet = w.add(2);
    auto supply = proxies(4);
    bindProxies(w.fleets, supply, defaults());
    w.converge();
    const auto recovery = defaults().recovery;
    const Tick at = epoch();
    auto &refused = fleet.members[0];
    applyOutcome(refused.health, answered(429, "quota", 600'000), recovery, at);
    for (int i = 0; i < 5; ++i)
        applyOutcome(refused.health, answered(502), recovery, at + 1);
    // The other member keeps working: the service is fine, so the refusal is not an outage.
    applyOutcome(fleet.members[1].health, answered(200), recovery, at + 1);
    replaceMembers(w.fleets, supply, {{}, {}, at + 2}, defaults());
    CHECK(fleet.members.size() == 2 && fleet.replacements.empty());
    CHECK(refused.health.cause == "rate_limit" && refused.health.frozen());
}

void refusedMembersAreNeverReplaced() {
    World w;
    auto &fleet = w.add(2);
    fleet.fleet.recoveryOverrides["onRefusal"] = "wait";
    auto supply = proxies(4);
    bindProxies(w.fleets, supply, defaults());
    w.converge();
    for (const std::string cause : {"auth", "rate_limit"}) {
        auto &member = fleet.members[0];
        member.health.circuit = cause == "auth" ? "paused" : "cooldown";
        member.health.cause = cause;
        const auto before = member;
        supply[0].state = ProxyState::Quarantine;
        lifecycle(w, supply, {{}, {}, epoch()});
        CHECK(fleet.members.size() == 2 && fleet.replacements.empty());
        CHECK(fleet.members[0].id == before.id && fleet.members[0].proxy == before.proxy);
    }
}

void crashDuringReplacementLeavesNoDuplicate() {
    for (const bool swapped : {false, true}) {
        World w;
        auto &fleet = w.add(2);
        auto supply = proxies(4);
        bindProxies(w.fleets, supply, defaults());
        w.converge();
        supply[0].state = ProxyState::Cooling;
        replaceMembers(w.fleets, supply, {{}, {}, epoch()}, defaults());
        if (swapped) { // stop after the swap
            w.converge();
            const auto plan = w.plan();
            CHECK(promote(fleet, plan.ready, epoch()));
        }
        fleet = FleetState::from(fleet.json()); // restart
        if (!swapped) {
            w.converge();
            const auto plan = w.plan();
            CHECK(promote(fleet, plan.ready, epoch()));
        }
        syncMembers(fleet);
        w.converge();
        CHECK(fleet.members.size() == 2 && fleet.replacements.size() == 1);
        CHECK(w.router.state.nodes.size() == 1 && w.router.state.connections.size() == 1);
    }
}

void rateLimitWaitSurvivesProxyDeath() {
    World w;
    auto &fleet = w.add(1);
    auto supply = proxies(3);
    bindProxies(w.fleets, supply, defaults());
    w.converge();
    const auto recovery = defaults().recovery;
    const Tick at = epoch();
    applyOutcome(fleet.members[0].health, answered(429, "quota", 600'000), recovery, at);
    supply[0].state = ProxyState::Quarantine;
    replaceMembers(w.fleets, supply, {{}, {}, at + 1}, defaults());
    CHECK(fleet.members.size() == 1 && fleet.members[0].health.until == at + 600'000);
    expireHealth(fleet.members[0].health, at + 599'000);
    CHECK(fleet.members[0].health.frozen());
    expireHealth(fleet.members[0].health, at + 600'000);
    replaceMembers(w.fleets, supply, {{}, {}, at + 600'000}, defaults());
    CHECK(fleet.members.size() == 2 && fleet.members[1].standby);
}

void replacementsAreLimitedPerHour() {
    World w;
    auto &fleet = w.add(2);
    fleet.fleet.recoveryOverrides["maxReplacementsPerHour"] = 1;
    auto supply = proxies(6);
    bindProxies(w.fleets, supply, defaults());
    w.converge();
    // One member at a time: a whole group out at once is an outage, not two broken members.
    supply[0].state = ProxyState::Cooling;
    lifecycle(w, supply, {{}, {}, epoch()});
    CHECK(fleet.replacements.size() == 1 && fleet.members.size() == 2);
    supply[1].state = ProxyState::Cooling; // the allowance for this hour is used up
    lifecycle(w, supply, {{}, {}, epoch() + 1});
    CHECK(fleet.replacements.size() == 1 && fleet.members.size() == 2);
    CHECK(fleet.members[1].failure == "proxy"); // still listed, out of rotation
}

OutputOutcome probeResult(int status, const std::string &error, bool established = true, bool proxyFailure = false) {
    auto outcome = answered(status, error);
    outcome.established = established;
    outcome.proxyFailure = proxyFailure;
    return outcome;
}

void proofOfASuccessor() {
    CHECK(judgeProof(probeResult(200, "")) == Proof::Proven);
    CHECK(judgeProof(probeResult(404, "http_404")) == Proof::Proven);
    CHECK(judgeProof(probeResult(503, "http_503")) == Proof::ServiceDown);
    CHECK(judgeProof(probeResult(429, "quota")) == Proof::Refused);
    CHECK(judgeProof(probeResult(401, "auth")) == Proof::Refused);
    CHECK(judgeProof(probeResult(503, "proxy_unavailable", false)) == Proof::Unreachable);
    CHECK(judgeProof(probeResult(502, "connect", false, true)) == Proof::Unreachable);
    CHECK(judgeProof(probeResult(504, "timeout")) == Proof::Unreachable);

    World w;
    auto &fleet = w.add(1);
    auto supply = proxies(4);
    bindProxies(w.fleets, supply, defaults());
    w.converge();
    supply[0].state = ProxyState::Cooling;
    ReplaceFacts facts{{}, {}, epoch(), true, 1000, 8000};
    replaceMembers(w.fleets, supply, facts, defaults());
    w.converge();
    fleet.members.back().verified = false;
    CHECK(!promote(fleet, w.plan().ready, facts.at)); // settled but unproven: no swap
    const auto first = fleet.members.back();
    CHECK(discardSuccessor(fleet, first.id, facts.at));
    replaceMembers(w.fleets, supply, facts, defaults());
    CHECK(successorOf(fleet, fleet.members[0].id) == nullptr); // waits its backoff
    facts.at += 1000;
    replaceMembers(w.fleets, supply, facts, defaults());
    const auto *second = successorOf(fleet, fleet.members[0].id);
    CHECK(second && second->proxy != first.proxy && second->clientId != first.clientId);
    CHECK(fleet.replacements.empty()); // only a swap counts as a replacement

    // Attempts are bounded even though they never use up a replacement.
    auto recovery = defaults().recovery;
    recovery.maxProbeAttemptsPerHour = 3;
    fleet.attempts = J::array({facts.at - 3, facts.at - 2, facts.at - 1});
    facts.backoffMs = facts.backoffMaxMs = 0;
    CHECK(!attemptAllowed(fleet, recovery, facts));
}

void restartBeforeTheFirstCheck() {
    World w;
    auto &fleet = w.add(2);
    bindProxies(w.fleets, proxies(2), defaults());
    for (int pass = 0; pass < 6; ++pass) // provisioned, never probed
        for (const auto &action : w.plan().actions)
            w.router.apply(action);
    const auto ids = std::pair(fleet.members[0].id, fleet.members[1].id);
    fleet = FleetState::from(fleet.json());
    syncMembers(fleet);
    bindProxies(w.fleets, proxies(2), defaults());
    CHECK(fleet.members.size() == 2 && ids == std::pair(fleet.members[0].id, fleet.members[1].id));
    StatusFacts facts;
    facts.provisioned = w.plan().provisioned;
    for (const auto &member : fleet.members) {
        facts.keyPresent.insert(member.id);
        facts.routable.insert(member.id);
    }
    const J status = fleetStatus(fleet, facts, epoch());
    CHECK(status["ready"] == 0 && status["members"][0]["reasonCode"] == "provisioning");
    CHECK(w.router.state.nodes.size() == 1 && w.router.state.connections.size() == 1);
}

void memberReasonCodes() {
    World w;
    auto &fleet = w.add(2);
    bindProxies(w.fleets, proxies(2), defaults());
    w.converge();
    StatusFacts facts;
    facts.provisioned = w.plan().provisioned;
    for (const auto &member : fleet.members) {
        facts.keyPresent.insert(member.id);
        facts.routable.insert(member.id);
    }
    const auto recovery = defaults().recovery;
    applyOutcome(fleet.members[0].health, answered(429, "quota", 600'000), recovery, 1000);
    applyOutcome(fleet.members[1].health, answered(401, "auth"), recovery, 1000);
    J rows = fleetStatus(fleet, facts, 2000)["members"];
    CHECK(rows[0]["reasonCode"] == "rate_limit" && rows[0]["nextAttemptAt"] == 601'000);
    CHECK(rows[1]["reasonCode"] == "auth" && rows[1]["nextAttemptAt"].is_null());
}

void aForeignConnectionKeepsItsNode() {
    World w;
    w.add(1, "direct");
    w.converge();
    J duplicate = w.router.state.nodes[0];
    duplicate["id"] = "duplicate";
    w.router.state.nodes.push_back(duplicate);
    w.router.state.connections.push_back(
        {{"id", "theirs"}, {"name", "Mine"}, {"provider", "duplicate"}, {"isActive", 1}});
    for (const auto &action : w.plan().actions)
        CHECK(action.kind != Kind::DeleteNode);
}

void loneMemberNeedsProxyEvidence() {
    for (const bool proxyFails : {false, true}) {
        World w;
        auto &fleet = w.add(1);
        auto supply = proxies(3);
        bindProxies(w.fleets, supply, defaults());
        w.converge();
        const auto recovery = defaults().recovery;
        auto &member = fleet.members[0];
        member.health.streak = recovery.replaceAfterFailures;
        member.health.streakSince = 5000;
        ReplaceFacts facts{{}, {}, 6000};
        replaceMembers(w.fleets, supply, facts, defaults()); // no probe yet: ask for one
        CHECK(fleet.members.size() == 1 && fleet.members[0].recheck);
        supply[0].checkedAt = 5500;
        supply[0].failing = proxyFails;
        replaceMembers(w.fleets, supply, facts, defaults());
        if (proxyFails)
            CHECK(fleet.members.size() == 2 && fleet.members[1].standby);
        else
            CHECK(fleet.members.size() == 1 && fleet.members[0].upstreamDown);
    }
    World unchecked;
    auto &fleet = unchecked.add(1);
    bindProxies(unchecked.fleets, proxies(2), defaults());
    unchecked.converge();
    fleet.members[0].health.streak = defaults().recovery.replaceAfterFailures;
    replaceMembers(unchecked.fleets, proxies(2), {{}, {}, 6000, false}, defaults()); // no check address
    CHECK(fleet.members.size() == 1 && fleet.members[0].upstreamDown);
}

void allProxiesDyingIsAProxyProblem() {
    World w;
    auto &fleet = w.add(3);
    fleet.fleet.recoveryOverrides["maxReplacementsPerHour"] = 2;
    auto supply = proxies(6);
    bindProxies(w.fleets, supply, defaults());
    w.converge();
    // Live traffic alone cannot condemn a whole group: the service may be the problem.
    for (int i = 0; i < 3; ++i)
        supply[i].state = ProxyState::Cooling;
    replaceMembers(w.fleets, supply, {{}, {}, epoch()}, defaults());
    // The whole group is out: wait, and ask the check address; no proxy is condemned yet.
    CHECK(fleet.members.size() == 3 && fleet.members[0].upstreamDown && !fleet.members[0].recheck);
    CHECK(checkAddressNeeded(w.fleets, supply, defaults()));
    // All checks fail and nothing has passed since: the check address may be down.
    for (auto &view : supply) {
        view.checkedAt = 100;
        view.probeFailed = true;
    }
    ReplaceFacts facts{{}, {}, epoch()};
    facts.checkAddress = CheckAddress::Unreachable; // inconclusive: no replacement, no verdict
    replaceMembers(w.fleets, supply, facts, defaults());
    CHECK(fleet.members.size() == 3 && fleet.members[0].upstreamDown);
    // Spares pass afterwards: the three proxies really are dead.
    for (int i = 3; i < 6; ++i) {
        supply[i].checkedAt = 200;
        supply[i].probeFailed = false;
    }
    lifecycle(w, supply, {{}, {}, epoch()});
    CHECK(fleet.replacements.size() == 2 && fleet.members.size() == 3);
}

void refusalStopStopsTheFleet() {
    World w;
    auto &fleet = w.add(2);
    fleet.fleet.recoveryOverrides["onRefusal"] = "replace";
    auto supply = proxies(6);
    bindProxies(w.fleets, supply, defaults());
    w.converge();
    const auto recovery = defaults().recovery;
    const Tick at = epoch();
    // An auth refusal is replaced whole: a successor with its own identity and its own proxy.
    auto &first = fleet.members[0];
    const auto original = first;
    applyOutcome(first.health, answered(401, "auth"), recovery, at);
    ReplaceFacts facts{{}, {}, at};
    replaceMembers(w.fleets, supply, facts, defaults());
    const auto *successor = successorOf(fleet, original.id);
    CHECK(successor && successor->clientId != original.clientId && successor->proxy != original.proxy);
    CHECK(fleet.members.size() == 3);
    // The successor is refused for the same reason: the fleet stops instead of looping.
    const auto next = successor->id;
    for (auto &member : fleet.members)
        if (member.id == next)
            applyOutcome(member.health, answered(401, "auth"), recovery, at + 1);
    replaceMembers(w.fleets, supply, facts, defaults());
    const J stop = refusalStop(fleet, defaults().recovery, at + 2);
    CHECK(!stop.is_null() && stop["code"] == "auth");
    CHECK(fleet.members.size() == 3); // no third member
    StatusFacts status;
    status.recovery = fleet.fleet.recovery(defaults());
    for (const auto &member : fleet.members) {
        status.keyPresent.insert(member.id);
        status.routable.insert(member.id);
    }
    status.provisioned = w.plan().provisioned;
    const J row = fleetStatus(fleet, status, at + 2);
    CHECK(row["phase"] == "blocked" && row["reason"]["code"] == "auth");
    CHECK(row["nextAttemptAt"].is_null()); // the operator has to act

    // A new fleet with the same history but no repeated refusal is not stopped.
    World fresh;
    auto &other = fresh.add(1);
    other.fleet.recoveryOverrides["onRefusal"] = "replace";
    CHECK(refusalStop(other, defaults().recovery, at).is_null());
}

void aRateLimitWaitOutlivesItsSuccessor() {
    World w;
    auto &fleet = w.add(1);
    fleet.fleet.recoveryOverrides["onRefusal"] = "replace";
    auto supply = proxies(3);
    bindProxies(w.fleets, supply, defaults());
    w.converge();
    const auto recovery = defaults().recovery;
    const Tick at = epoch();
    applyOutcome(fleet.members[0].health, answered(429, "quota", 600'000), recovery, at);
    // No successor is created before the wait ends: nothing to swap in early.
    replaceMembers(w.fleets, supply, {{}, {}, at + 1}, defaults());
    CHECK(fleet.members.size() == 1);
    // Once it ends, the successor exists; the swap still waits for nothing, it happens at once.
    replaceMembers(w.fleets, supply, {{}, {}, at + 600'000}, defaults());
    const auto *successor = successorOf(fleet, fleet.members[0].id);
    CHECK(successor != nullptr && successor->standby);
    w.converge(); // provisioned and verified
    CHECK(promote(fleet, w.plan().ready, at + 600'000, true));
    CHECK(fleet.replacements.size() == 1);
    w.converge(); // the old member is gone
    CHECK(fleet.members.size() == 1);
}

void aSharedOutageReplacesNobody() {
    World w;
    auto &fleet = w.add(3);
    auto supply = proxies(6);
    bindProxies(w.fleets, supply, defaults());
    w.converge();
    const auto recovery = defaults().recovery;
    for (auto &member : fleet.members) { // every member fails at the same moment
        member.health.streak = recovery.replaceAfterFailures;
        member.health.streakSince = 1000;
        member.health.lastOkAt = 10;
    }
    ReplaceFacts facts{{}, {}, 2000};
    replaceMembers(w.fleets, supply, facts, defaults());
    CHECK(fleet.members.size() == 3 && fleet.replacements.empty());
    CHECK(checkAddressNeeded(w.fleets, supply, defaults())); // ask the address directly
    for (const auto &member : fleet.members)
        CHECK(member.upstreamDown); // waiting, and saying so
    StatusFacts status;
    status.recovery = recovery;
    for (const auto &member : fleet.members) {
        status.keyPresent.insert(member.id);
        status.routable.insert(member.id);
    }
    status.provisioned = w.plan().provisioned;
    const J row = fleetStatus(fleet, status, 3000);
    CHECK(row["phase"] == "blocked" && row["reason"]["code"] == "outage");

    // An unreachable check address is inconclusive: still nobody is replaced.
    facts.checkAddress = CheckAddress::Unreachable;
    replaceMembers(w.fleets, supply, facts, defaults());
    CHECK(fleet.members.size() == 3);

    // A reachable address and a dead proxy are proof enough: exactly one member is replaced.
    supply[0].state = ProxyState::Quarantine;
    supply[0].probeFailed = true;
    fleet.members[0].health.streak = 0;
    fleet.members[0].health.lastOkAt = 0;
    for (std::size_t i = 1; i < fleet.members.size(); ++i) { // the other two answer again
        fleet.members[i].health.streak = 0;
        fleet.members[i].health.lastOkAt = 2500;
    }
    facts.checkAddress = CheckAddress::Reachable;
    lifecycle(w, supply, facts);
    CHECK(fleet.replacements.size() == 1);
}

void loopbackEntriesNeedATrustedLoopbackSource() {
    // Typed in by hand: loopback stays allowed.
    CHECK(!endpoint("127.0.0.1:8080", "http", true).empty());
    CHECK(endpoint("10.0.0.5:8080", "http", false).empty());
    CHECK(endpoint("127.0.0.1:8080", "http", false).empty());
    CHECK(endpoint("192.168.1.1:8080", "http", false).empty());
    CHECK(endpoint("169.254.1.1:8080", "http", false).empty());
    CHECK(endpoint("8.8.8.8:8080", "http", false) == "http://8.8.8.8:8080");
    // A trusted source whose own address is a literal loopback IP may list loopback proxies.
    CHECK(!endpoint("127.0.0.1:8080", "http", false, true).empty());
    CHECK(endpoint("10.0.0.5:8080", "http", false, true).empty()); // private stays excluded
    CHECK(loopbackSourceAllowed(true, "http://127.0.0.1:9000/list.txt"));
    CHECK(loopbackSourceAllowed(true, "https://127.0.0.2/list.txt"));
    CHECK(!loopbackSourceAllowed(false, "http://127.0.0.1:9000/list.txt")); // not trusted
    CHECK(!loopbackSourceAllowed(true, "http://localhost:9000/list.txt"));  // a name never qualifies
    CHECK(!loopbackSourceAllowed(true, "http://example.test/list.txt"));
    CHECK(!loopbackSourceAllowed(true, "file:list.txt"));                   // no host to trust
}

void failurePoliciesAndLimits() {
    const auto recovery = defaults().recovery;
    // Everyone failing at once means the upstream is down.
    World down;
    auto &all = down.add(2);
    bindProxies(down.fleets, proxies(4), defaults());
    down.converge();
    for (auto &member : all.members) {
        member.health.streak = recovery.replaceAfterFailures;
        member.health.streakSince = 1000;
        member.health.lastOkAt = 10;
    }
    replaceMembers(down.fleets, proxies(4), {{}, {}, 2000}, defaults());
    CHECK(all.members.size() == 2);
    all.members[1].health.streak = 0;
    all.members[1].health.lastOkAt = 1500;
    replaceMembers(down.fleets, proxies(4), {{}, {}, 2000}, defaults());
    CHECK(all.members.size() == 3 && all.members.back().standby);

    for (const std::string policy : {"rebind-proxy", "stop"}) {
        World w;
        auto &fleet = w.add(1);
        fleet.fleet.recoveryOverrides["onFailure"] = policy;
        auto supply = proxies(2);
        bindProxies(w.fleets, supply, defaults());
        w.converge();
        const auto before = fleet.members[0];
        supply[0].state = ProxyState::Cooling;
        lifecycle(w, supply, {{}, {}, epoch()});
        CHECK(fleet.members.size() == 1 && fleet.members[0].clientId == before.clientId);
        CHECK(fleet.members[0].proxy == (policy == "stop" ? before.proxy : supply[1].url));
    }

    World limited;
    auto &fleet = limited.add(1);
    fleet.fleet.recoveryOverrides["maxReplacementsPerHour"] = 0;
    auto supply = proxies(2);
    bindProxies(limited.fleets, supply, defaults());
    limited.converge();
    supply[0].state = ProxyState::Cooling;
    replaceMembers(limited.fleets, supply, {{}, {}, epoch()}, defaults());
    CHECK(fleet.members.size() == 1 && fleet.members[0].failure == "proxy");
}
} // namespace
