// Planner, binding and state machines of the control plane, without any network.
#include "control_world.hpp"
#include "control_lifecycle.hpp"

using namespace anydrip;

namespace {
void failedPoolJobsDoNotTerminate() {
    asio::thread_pool pool{1};
    std::atomic_int failed = 0, ran = 0;
    postGuarded(pool, [] { throw std::runtime_error("fetch threw"); }, [&] { ++failed; });
    postGuarded(pool, [&] { ++ran; }, [&] { ++failed; });
    pool.join();
    CHECK(failed == 1 && ran == 1);
}

void countChangesReuseNumbers() {
    World w;
    auto &fleet = w.add(5, "direct");
    w.converge();
    fleet.fleet.count = 4;
    syncMembers(fleet);
    fleet.fleet.count = 5; // before the retired member is gone from 9Router
    syncMembers(fleet);
    std::multiset<int> numbers;
    for (const auto &member : fleet.members)
        if (member.active())
            numbers.insert(member.index);
    CHECK(numbers == std::multiset<int>({1, 2, 3, 4, 5}));
}

void provisioningAndScaling() {
    World w;
    auto &fleet = w.add(5);
    bindProxies(w.fleets, proxies(5), defaults());
    CHECK(bound(fleet).size() == 5);
    CHECK(proxyNeed(w.fleets) == 5);
    w.converge();
    CHECK(w.router.state.nodes.size() == 1);
    CHECK(w.router.state.connections.size() == 1);
    CHECK(w.router.state.nodes[0]["name"] == "Lab" && w.router.state.nodes[0]["prefix"] == "Lab");
    CHECK(w.router.state.nodes[0]["baseUrl"] == bridge + "/f1/v1");
    CHECK(w.router.state.connections[0]["name"] == "Lab");
    CHECK(w.plan().provisioned.size() == 1 && w.plan().provisioned.contains("f1"));
    CHECK(w.converge() == 0); // idempotent
    std::set<std::string> identities;
    for (const auto &member : fleet.members)
        identities.insert({member.clientId, member.machineId});
    CHECK(identities.size() == 10);

    const auto first = fleet.members.front();
    fleet.fleet.count = 2;
    syncMembers(fleet);
    w.converge();
    CHECK(fleet.members.size() == 2);
    CHECK(w.router.state.nodes.size() == 1 && w.router.state.connections.size() == 1);
    CHECK(fleet.members.front().clientId == first.clientId && fleet.members.front().proxy == first.proxy);

    fleet.fleet.count = 3;
    syncMembers(fleet);
    bindProxies(w.fleets, proxies(5), defaults());
    w.converge();
    CHECK(w.router.state.nodes.size() == 1 && w.router.state.connections.size() == 1);
}

void partialFailureAndRestart() {
    World w;
    auto &fleet = w.add(3);
    bindProxies(w.fleets, proxies(3), defaults());
    // Only the first write of the first pass reaches 9Router, and its answer is lost.
    const auto first = w.plan();
    CHECK(!first.actions.empty());
    w.router.apply(first.actions.front());
    // Restart: persisted members are all that survives.
    fleet = FleetState::from(fleet.json());
    w.converge();
    CHECK(w.router.state.nodes.size() == 1);
    CHECK(w.router.state.connections.size() == 1);

    // A write that committed twice leaves a duplicate under the reserved name.
    J copy = w.router.state.nodes[0];
    copy["id"] = "duplicate";
    w.router.state.nodes.push_back(copy);
    w.converge();
    CHECK(w.router.state.nodes.size() == 1);

    // Resources removed by hand come back.
    w.router.state.connections.erase(0);
    w.converge();
    CHECK(w.router.state.connections.size() == 1);
}

void foreignMembersAndRemoval() {
    World w;
    w.router.state.nodes.push_back({{"id", "other"}, {"name", "Mine"}, {"prefix", "mine"}});
    w.router.state.connections.push_back(
        {{"id", "theirs"}, {"name", "Mine"}, {"provider", "other"}, {"isActive", true}});
    auto &fleet = w.add(2);
    bindProxies(w.fleets, proxies(2), defaults());
    w.converge();
    CHECK(w.router.state.nodes.size() == 2 && w.router.state.connections.size() == 2);

    fleet.fleet.enabled = false; // pause: the fleet's connection goes inactive, resources stay
    w.converge();
    CHECK(w.router.state.nodes.size() == 2);
    const auto mine = std::find_if(w.router.state.connections.begin(), w.router.state.connections.end(),
                                   [](const J &row) { return row["name"] == "Lab"; });
    CHECK(mine != w.router.state.connections.end() && (*mine)["isActive"] == false);
    fleet.fleet.enabled = true;
    w.converge();
    CHECK(mine->value("isActive", false) == true);

    fleet.removing = true;
    syncMembers(fleet);
    w.converge();
    CHECK(fleet.members.empty());
    CHECK(w.router.state.nodes.size() == 1 && w.router.state.nodes[0]["id"] == "other");
    CHECK(w.router.state.connections.size() == 1 && w.router.state.connections[0]["id"] == "theirs");
}

void ownProviderIsDeletedWithItsFleet() {
    World w;
    auto &fleet = w.add(1, "direct");
    w.converge();
    CHECK(w.router.state.nodes.size() == 1 && w.router.state.connections.size() == 1);
    fleet.removing = true;
    syncMembers(fleet);
    w.converge();
    CHECK(w.router.state.nodes.empty() && w.router.state.connections.empty());
}

void missingKeyAndProxyShortage() {
    World w;
    auto &fleet = w.add(3);
    w.noKey.insert(fleet.members[2].id);
    bindProxies(w.fleets, proxies(2), defaults());
    CHECK(bound(fleet).size() == 2); // not enough proxies: never shared in exclusive mode
    w.converge();
    CHECK(w.router.state.nodes.size() == 1);

    StatusFacts facts;
    for (const auto &member : fleet.members) {
        if (!w.noKey.contains(member.id))
            facts.keyPresent.insert(member.id);
        if (!member.proxy.empty())
            facts.routable.insert(member.id);
    }
    facts.provisioned = w.plan().provisioned;
    J status = fleetStatus(fleet, facts, epoch());
    CHECK(status["phase"] == "degraded" && status["ready"] == 2 && status["desired"] == 3);
    CHECK(status["reason"]["code"] == "missing_key");
    CHECK(str(status["reason"], "action").find("ANYDRIP_KEY_LAB") != std::string::npos);

    facts.keyPresent.insert(fleet.members[2].id);
    status = fleetStatus(fleet, facts, epoch());
    CHECK(status["reason"]["code"] == "proxy_shortage");

    facts.routable.clear();
    facts.provisioned.clear();
    status = fleetStatus(fleet, facts, epoch());
    CHECK(status["phase"] == "supplying");
    facts.routerStatus = 0;
    status = fleetStatus(fleet, facts, epoch());
    CHECK(status["phase"] == "blocked" && status["reason"]["code"] == "router_unreachable");
}

void rebindingFollowsProxyEvidence() {
    World w;
    auto &fleet = w.add(2);
    fleet.fleet.recoveryOverrides["onFailure"] = "rebind-proxy";
    auto supply = proxies(3);
    bindProxies(w.fleets, supply, defaults());
    const auto held = fleet.members[0].proxy, other = fleet.members[1].proxy;
    CHECK(held == supply[0].url);
    for (const auto state : {ProxyState::Stale, ProxyState::Suspect}) {
        supply[0].state = state; // not proven bad
        bindProxies(w.fleets, supply, defaults());
        CHECK(fleet.members[0].proxy == held);
    }
    supply[0].state = ProxyState::Cooling;
    bindProxies(w.fleets, supply, defaults());
    CHECK(fleet.members[0].proxy == supply[2].url && fleet.members[1].proxy == other);
    supply[2].state = ProxyState::Blocked; // the user wins
    bindProxies(w.fleets, supply, defaults());
    CHECK(fleet.members[0].proxy.empty());
    supply.erase(supply.begin() + 1); // removed from the inventory
    bindProxies(w.fleets, supply, defaults());
    CHECK(fleet.members[1].proxy.empty());

    // A refused identity never moves the binding while the fleet waits instead of replacing it.
    fleet.fleet.recoveryOverrides["onRefusal"] = "wait";
    supply = proxies(4);
    bindProxies(w.fleets, supply, defaults());
    auto &member = fleet.members[0];
    const auto kept = member.proxy;
    member.health.circuit = "paused";
    member.health.cause = "auth";
    for (auto &view : supply)
        if (view.url == kept)
            view.state = ProxyState::Quarantine;
    bindProxies(w.fleets, supply, defaults());
    CHECK(member.proxy == kept);
}

void sharedModes() {
    World w;
    auto &fleet = w.add(4, "sticky");
    bindProxies(w.fleets, proxies(2), defaults());
    CHECK(bound(fleet).size() == 2);
    for (const auto &member : fleet.members)
        CHECK(!member.proxy.empty());
    fleet.fleet.proxyMode = "round-robin";
    CHECK(routesFor(w.fleets, fleet, fleet.members[0], proxies(3)).size() == 3);
}

void memberHealth() {
    const auto recovery = defaults().recovery;
    const Tick at = 1'000'000;
    MemberHealth health;
    CHECK(applyOutcome(health, answered(401, "auth"), recovery, at) == HealthEffect::Paused);
    applyOutcome(health, answered(200), recovery, at + 1);
    expireHealth(health, at + 100'000'000);
    CHECK(health.circuit == "paused" && health.frozen()); // only the user can lift it
    retryHealth(health);
    CHECK(health.circuit == "closed");

    CHECK(applyOutcome(health, answered(429, "quota", 5'000'000), recovery, at) == HealthEffect::RateLimited);
    CHECK(health.until == at + 5'000'000 && health.frozen());
    retryHealth(health);
    applyOutcome(health, answered(429, "quota", 1), recovery, at);
    CHECK(health.until == at + recovery.rateLimitWaitSec * 1000LL);
    expireHealth(health, health.until);
    CHECK(health.circuit == "closed");

    for (int i = 1; i < recovery.replaceAfterFailures; ++i)
        applyOutcome(health, answered(503), recovery, at);
    CHECK(health.circuit == "closed");
    applyOutcome(health, answered(503), recovery, at);
    CHECK(health.circuit == "cooldown" && health.cause == "provider_errors" && !health.frozen());

    MemberHealth clean;
    CHECK(applyOutcome(clean, answered(503, "provider_cooldown"), recovery, at) == HealthEffect::Ignored);
    auto shielded = answered(502, "connect");
    shielded.shielded = true;
    shielded.established = false;
    CHECK(applyOutcome(clean, shielded, recovery, at) == HealthEffect::Ignored);
    CHECK(clean.requests == 0);
}

void proxyStates() {
    ProxyPolicy policy;
    policy.protocols = {"http"};
    policy.trustedSources = {"good"};
    policy.freshMs = 1000;
    policy.quarantineAfter = 2;
    ProxyRecord r;
    r.url = "http://10.0.0.1:80";
    r.sources = {"other"};
    CHECK(classify(r, policy, 10).state == ProxyState::Unadmitted);
    r.sources.push_back("good");
    CHECK(classify(r, policy, 10).state == ProxyState::Unchecked);
    applyCheck(r, {false, true, "denied", 1}, policy, 10); // the probe refused us: no evidence
    CHECK(classify(r, policy, 10).state == ProxyState::Unchecked);
    applyCheck(r, {true, false, "", 5}, policy, 10);
    CHECK(classify(r, policy, 20).state == ProxyState::Usable);
    CHECK(classify(r, policy, 2000).state == ProxyState::Stale);
    applyCheck(r, {false, false, "connect", 5}, policy, 30);
    CHECK(classify(r, policy, 30).state == ProxyState::Suspect);
    applyCheck(r, {false, false, "connect", 5}, policy, 40);
    CHECK(classify(r, policy, 40).state == ProxyState::Quarantine);
    applyCheck(r, {true, false, "", 5}, policy, 50);
    CHECK(classify(r, policy, 50).state == ProxyState::Usable);
    applyTrafficFailure(r, 2, 500, 60);
    CHECK(classify(r, policy, 60).state == ProxyState::Usable);
    applyTrafficFailure(r, 2, 500, 61);
    CHECK(classify(r, policy, 62).state == ProxyState::Cooling);
    CHECK(classify(r, policy, 600).state == ProxyState::Stale); // must pass a check again
    blockProxy(r);
    policy.admission = Admission::AnyPassing;
    CHECK(classify(r, policy, 700).state == ProxyState::Blocked);
    allowProxy(r);
    policy.admission = Admission::Manual;
    CHECK(classify(r, policy, 700).state != ProxyState::Unadmitted);

    const auto legacy = ProxyRecord::from("http://10.0.0.2:80", {{"enabled", false}, {"status", "healthy"}});
    CHECK(legacy.blocked);
}

void fleetInput() {
    auto rejects = [](const J &body, const std::string &field) {
        try {
            parseFleet(body, defaults());
        } catch (const ApiError &error) {
            return error.field == field;
        }
        return false;
    };
    J body = fleetBody(2);
    body["upstream"]["keyEnv"] = "API_KEY";
    CHECK(rejects(body, "upstream.keyEnv"));
    body = fleetBody(2);
    body["identity"] = {{"clientHeader", "Authorization"}};
    CHECK(rejects(body, "identity.clientHeader"));
    CHECK(rejects(fleetBody(0), "count"));
    body = fleetBody(1);
    body["upstream"]["baseUrl"] = "http://user:secret@host/v1";
    CHECK(rejects(body, "upstream.baseUrl"));
    body = fleetBody(1);
    body["recovery"] = {{"authAction", "rotate"}};
    CHECK(rejects(body, "recovery.authAction"));
    body = fleetBody(1);
    body["upstream"]["keyEnv"] = "ANYDRIP_KEY_LAB_{n}";
    CHECK(memberKeyEnv(parseFleet(body, defaults()), 7) == "ANYDRIP_KEY_LAB_7");
}
} // namespace

int main() {
    provisioningAndScaling();
    partialFailureAndRestart();
    foreignMembersAndRemoval();
    ownProviderIsDeletedWithItsFleet();
    missingKeyAndProxyShortage();
    rebindingFollowsProxyEvidence();
    brokenMembersAreReplacedWhole();
    refusedMembersAreNeverReplaced();
    failurePoliciesAndLimits();
    proofOfASuccessor();
    lateErrorsDoNotEndARateLimit();
    aRateLimitSurvivesLateResults();
    refusalStopStopsTheFleet();
    aRateLimitWaitOutlivesItsSuccessor();
    aSharedOutageReplacesNobody();
    loopbackEntriesNeedATrustedLoopbackSource();
    restartBeforeTheFirstCheck();
    memberReasonCodes();
    aForeignConnectionKeepsItsNode();
    loneMemberNeedsProxyEvidence();
    allProxiesDyingIsAProxyProblem();
    crashDuringReplacementLeavesNoDuplicate();
    rateLimitWaitSurvivesProxyDeath();
    replacementsAreLimitedPerHour();
    failedPoolJobsDoNotTerminate();
    countChangesReuseNumbers();
    sharedModes();
    memberHealth();
    proxyStates();
    fleetInput();
    std::cout << "control checks passed\n";
}
