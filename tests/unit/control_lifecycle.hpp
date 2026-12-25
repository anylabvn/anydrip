#pragma once
// Member lifecycle: replacement of broken members, and what must never trigger it.
#include "control_world.hpp"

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
    const auto position = w.combo();
    supply[1].state = ProxyState::Cooling;
    lifecycle(w, supply, {{}, {}, epoch()});
    CHECK(fleet.members.size() == 3 && fleet.replacements.size() == 1);
    const auto &next = fleet.members[1];
    CHECK(next.replaces == old.id && !next.standby && next.proxy == supply[3].url);
    CHECK(next.clientId != old.clientId && next.machineId != old.machineId);
    CHECK(fleet.members[0].clientId == kept.clientId && fleet.members[0].proxy == kept.proxy);
    CHECK(fleet.replacements[0]["reason"] == "proxy");
    CHECK(w.combo().size() == 3 && w.combo()[0] == position[0] && w.combo()[2] == position[2]);
    CHECK(w.combo()[1] == next.prefix + "/m1");
    CHECK(w.router.state.nodes.size() == 3 && w.router.state.connections.size() == 3);

    // Without a spare proxy the broken member stays listed, but out of the combo.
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
}

void refusedMembersAreNeverReplaced() {
    World w;
    auto &fleet = w.add(2);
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
        if (swapped) { // stop after the swap, before the old node and connection are gone
            w.converge();
            CHECK(promote(fleet, w.plan().ready, epoch()));
        } else // stop half way through creating the successor
            w.router.apply(w.plan().actions.front());
        fleet = FleetState::from(fleet.json()); // restart
        w.ledgers.clear();
        if (!swapped) {
            w.converge();
            CHECK(promote(fleet, w.plan().ready, epoch()));
        }
        syncMembers(fleet);
        w.converge();
        CHECK(fleet.members.size() == 2 && fleet.replacements.size() == 1);
        CHECK(w.router.state.nodes.size() == 2 && w.router.state.connections.size() == 2);
        CHECK(w.combo().size() == 2);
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
    supply[0].state = supply[1].state = ProxyState::Cooling;
    lifecycle(w, supply, {{}, {}, epoch()});
    CHECK(fleet.replacements.size() == 1 && fleet.members.size() == 2);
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
    CHECK(w.router.state.nodes.size() == 2 && w.router.state.connections.size() == 2);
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
    CHECK(fleet.members.size() == 3 && fleet.members[0].upstreamDown && fleet.members[0].recheck);
    // All checks fail and nothing has passed since: the check address may be down.
    for (auto &view : supply) {
        view.checkedAt = 100;
        view.probeFailed = true;
    }
    replaceMembers(w.fleets, supply, {{}, {}, epoch()}, defaults());
    CHECK(fleet.members.size() == 3);
    // Spares pass afterwards: the three proxies really are dead.
    for (int i = 3; i < 6; ++i) {
        supply[i].checkedAt = 200;
        supply[i].probeFailed = false;
    }
    lifecycle(w, supply, {{}, {}, epoch()});
    CHECK(fleet.replacements.size() == 2 && fleet.members.size() == 3);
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
