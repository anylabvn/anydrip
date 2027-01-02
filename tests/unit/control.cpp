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
    CHECK(health.until == at + msUntilUtcMidnight(at) && health.frozen()); // wait reaches the UTC reset
    retryHealth(health);
    applyOutcome(health, answered(429, "quota", 1), recovery, at);
    CHECK(health.until == at + msUntilUtcMidnight(at));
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
    CHECK(r.avgMs == 5);
    applyCheck(r, {true, false, "", 9}, policy, 11);
    CHECK(r.avgMs == 6); // smoothed: (5 * 3 + 9 + 2) / 4
    CHECK(classify(r, policy, 20).state == ProxyState::Usable);
    CHECK(classify(r, policy, 2000).state == ProxyState::Stale);
    policy.protocols = {"https"};
    CHECK(classify(r, policy, 20).state == ProxyState::Excluded);
    policy.protocols = {"http"};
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
    // A provider 429 through this exit cools the proxy until the next daily reset.
    applyCheck(r, {false, false, "rate_limited", 5, true, 1000}, policy, 700);
    const Tick reset = 700 + msUntilUtcMidnight(700);
    CHECK(classify(r, policy, 700).state == ProxyState::Cooling);
    CHECK(classify(r, policy, reset - 1).state == ProxyState::Cooling);
    CHECK(classify(r, policy, reset).state == ProxyState::Stale);
    blockProxy(r);
    policy.admission = Admission::AnyPassing;
    CHECK(classify(r, policy, 700).state == ProxyState::Blocked);
    allowProxy(r);
    policy.admission = Admission::Manual;
    CHECK(classify(r, policy, 700).state != ProxyState::Unadmitted);

    const auto legacy = ProxyRecord::from("http://10.0.0.2:80", {{"enabled", false}, {"status", "healthy"}});
    CHECK(legacy.blocked);
    const auto restored = ProxyRecord::from("http://10.0.0.3:80", r.json());
    CHECK(restored.avgMs == 6 && restored.latency() == 6);
}

void supplyViews() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-supply-" + uid());
    {
        Database db(dir.string());
        auto seed = [&](const std::string &url, int passed, int total, int ms, int avgMs) {
            ProxyRecord r;
            r.url = url;
            r.allowed = true;
            r.total = total;
            r.passed = passed;
            r.ms = ms;
            r.avgMs = avgMs;
            r.verifiedAt = r.checkedAt = epoch();
            db.put("proxy:" + url, r.json());
        };
        seed("http://10.0.0.1:80", 10, 10, 5, 200); // one fast probe, slow on average
        seed("http://10.0.0.2:80", 10, 10, 50, 40); // steady
        seed("http://10.0.0.3:80", 9, 10, 10, 10);  // lower quality
        SupplyHooks hooks{[](std::function<void()>) {}, [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, dir.string(), hooks);
        SupplyConfig config;
        config.policy.admission = Admission::AnyPassing;
        config.policy.protocols = {"http"};
        config.policy.freshMs = 60000;
        supply.configure(config);
        const auto views = supply.views();
        CHECK(views.size() == 3);
        CHECK(views[0].url == "http://10.0.0.2:80"); // steady latency beats one lucky probe
        CHECK(views[1].url == "http://10.0.0.1:80");
        CHECK(views[2].url == "http://10.0.0.3:80");
        CHECK(supply.usableCount() == 3);
        CHECK(supply.snapshot().at("usable") == 3);
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

void supplyQueriesAndCaches() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-supply-query-" + uid());
    {
        Database db(dir.string());
        auto seed = [&](const std::string &url, int passed, int total, int ms, int avgMs, bool verified,
                        const std::vector<std::string> &sources, int failures = 0) {
            ProxyRecord r;
            r.url = url;
            r.allowed = true;
            r.total = total;
            r.passed = passed;
            r.ms = ms;
            r.avgMs = avgMs;
            r.failures = failures;
            r.verifiedAt = verified ? epoch() : 0;
            r.checkedAt = verified ? epoch() : 0;
            r.sources = sources;
            db.put("proxy:" + url, r.json());
        };
        seed("http://10.0.0.1:80", 2, 2, 10, 10, true, {"src-a", "src-b"});
        seed("http://10.0.0.2:80", 0, 0, 0, 0, false, {"src-a"});
        seed("http://10.0.0.3:80", 0, 1, 20, 20, true, {"src-b"}, 1);
        seed("http://10.0.0.4:80", 1, 1, 5, 5, true, {"src-a"});
        seed("https://10.0.0.5:443", 1, 1, 5, 5, true, {"src-a"});
        db.put("source:src-a", {{"url", "http://127.0.0.1:1/list"}, {"protocol", "http"}, {"enabled", true},
                                {"trusted", true}, {"rev", "r1"}, {"updated", epoch()}, {"count", 7}});
        db.put("source:src-b", {{"url", "http://127.0.0.1:2/list"}, {"protocol", "http"}, {"enabled", true},
                                {"trusted", true}, {"rev", "r2"}, {"updated", epoch()}, {"count", 3}});
        SupplyHooks hooks{[](std::function<void()>) {}, [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, dir.string(), hooks);
        SupplyConfig config;
        config.policy.admission = Admission::AnyPassing;
        config.policy.protocols = {"http"};
        config.policy.freshMs = 60000;
        config.checkConcurrency = 1;
        config.fetchConcurrency = 1;
        config.maxEntries = 100;
        config.sourceBytes = 1024 * 1024;
        supply.configure(config);

        const auto &views = supply.views();
        CHECK(views.size() == 5);
        CHECK(views[0].url == "http://10.0.0.4:80" && views[1].url == "https://10.0.0.5:443" &&
              views[2].url == "http://10.0.0.1:80" && views[3].url == "http://10.0.0.2:80" &&
              views[4].url == "http://10.0.0.3:80");

        const auto usable = supply.list({{"filter", {{"state", "usable"}}}});
        CHECK(usable["total"] == 2 && usable["rows"].size() == 2);
        CHECK(usable["rows"][0]["url"] == "http://10.0.0.1:80" && usable["rows"][1]["url"] == "http://10.0.0.4:80");
        CHECK(supply.list({{"filter", {{"protocol", "http"}}}})["total"] == 4);
        CHECK(supply.list({{"filter", {{"source", "src-a"}}}})["total"] == 4);
        CHECK(supply.list({{"filter", {{"text", "10.0.0.4"}}}})["total"] == 1);
        const auto byMs = supply.list({{"sort", "ms"}});
        CHECK(byMs["rows"][0]["url"] == "http://10.0.0.2:80" && byMs["rows"][0]["ms"].is_null() &&
              byMs["rows"][0]["quality"].is_null());
        CHECK(byMs["rows"][1]["url"] == "http://10.0.0.4:80" && byMs["rows"][2]["url"] == "https://10.0.0.5:443" &&
              byMs["rows"][3]["url"] == "http://10.0.0.1:80" && byMs["rows"][4]["url"] == "http://10.0.0.3:80");
        const auto byMsDesc = supply.list({{"sort", "-ms"}});
        CHECK(byMsDesc["rows"][0]["url"] == "http://10.0.0.3:80" && byMsDesc["rows"][1]["url"] == "http://10.0.0.1:80" &&
              byMsDesc["rows"][2]["url"] == "http://10.0.0.4:80" && byMsDesc["rows"][3]["url"] == "https://10.0.0.5:443" &&
              byMsDesc["rows"][4]["url"] == "http://10.0.0.2:80" && byMsDesc["rows"][4]["ms"].is_null());
        const auto byQuality = supply.list({{"sort", "quality"}});
        CHECK(byQuality["rows"][0]["url"] == "http://10.0.0.2:80" && byQuality["rows"][1]["url"] == "http://10.0.0.3:80" &&
              byQuality["rows"][2]["url"] == "http://10.0.0.1:80" && byQuality["rows"][3]["url"] == "http://10.0.0.4:80" &&
              byQuality["rows"][4]["url"] == "https://10.0.0.5:443");
        const auto byQualityDesc = supply.list({{"sort", "-quality"}});
        CHECK(byQualityDesc["rows"][0]["url"] == "http://10.0.0.1:80" &&
              byQualityDesc["rows"][1]["url"] == "http://10.0.0.4:80" &&
              byQualityDesc["rows"][2]["url"] == "https://10.0.0.5:443" &&
              byQualityDesc["rows"][3]["url"] == "http://10.0.0.3:80" &&
              byQualityDesc["rows"][4]["url"] == "http://10.0.0.2:80");
        const auto page = supply.list({{"sort", "url"}, {"offset", 1}, {"limit", 2}});
        CHECK(page["total"] == 5 && page["rows"].size() == 2 && page["rows"][0]["url"] == "http://10.0.0.2:80" &&
              page["rows"][1]["url"] == "http://10.0.0.3:80");
        CHECK_THROWS(supply.list({{"sort", "bogus"}}));

        const auto sources = supply.sources();
        CHECK(sources.size() == 2 && sources[0]["name"] == "src-a" && sources[1]["name"] == "src-b");
        CHECK(sources[0]["yield"]["listed"] == 7 && sources[0]["yield"]["held"] == 4 &&
              sources[0]["yield"]["checked"] == 3 && sources[0]["yield"]["passed"] == 3 &&
              sources[0]["yield"]["usable"] == 2);
        CHECK(sources[1]["yield"]["listed"] == 3 && sources[1]["yield"]["held"] == 2 &&
              sources[1]["yield"]["checked"] == 2 && sources[1]["yield"]["passed"] == 1 &&
              sources[1]["yield"]["usable"] == 1);

        auto snapshot = supply.snapshot();
        CHECK(snapshot["total"] == 5 && snapshot["usable"] == 2);
        CHECK(snapshot["byState"]["usable"] == 2 && snapshot["byState"]["unchecked"] == 1 &&
              snapshot["byState"]["suspect"] == 1 && snapshot["byState"]["excluded"] == 1);
        CHECK(snapshot["byProtocol"]["http"] == 4 && snapshot["byProtocol"]["https"] == 1 &&
              snapshot["usableByProtocol"]["http"] == 2);
        CHECK(snapshot["bySource"]["src-a"] == 4 && snapshot["bySource"]["src-b"] == 2);

        supply.trafficFailure("http://10.0.0.1:80", 1, 60000);
        snapshot = supply.snapshot();
        CHECK(snapshot["usable"] == 1 && snapshot["byState"]["cooling"] == 1 && snapshot["byState"]["usable"] == 1);
        CHECK(supply.hasCandidates()); // cooling record is due and unchecked record remains
        supply.apply("block", J::array({"http://10.0.0.2:80"}));
        CHECK(supply.hasCandidates()); // cooling record is still due
        supply.apply("block", J::array({"http://10.0.0.1:80"}));
        CHECK(!supply.hasCandidates()); // only usable/suspect/excluded/blocked records remain
        supply.recheck("http://10.0.0.4:80");
        CHECK(supply.hasCandidates());
        supply.apply("block", J::array({"http://10.0.0.4:80"}));
        CHECK(!supply.hasCandidates());

        CHECK(supply.add("http://10.0.0.6:80\nhttp://10.0.0.6:80\n") == 1);
        snapshot = supply.snapshot();
        CHECK(snapshot["total"] == 6 && snapshot["bySource"]["manual"] == 1);
        CHECK(supply.list({{"filter", {{"source", "manual"}}}})["total"] == 1);
        CHECK(supply.add("http://10.0.0.7:80") == 1);
        CHECK(supply.snapshot()["bySource"]["manual"] == 2);

        for (int i = 0; i < 6; ++i) {
            config.checkConcurrency = i % 2 ? 2 : 1;
            config.fetchConcurrency = i % 2 ? 2 : 1;
            supply.configure(config);
        }
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

void supplyCacheExpiry() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-supply-expiry-" + uid());
    {
        Database db(dir.string());
        ProxyRecord r;
        r.url = "http://10.0.0.1:80";
        r.allowed = true;
        r.total = 1;
        r.passed = 1;
        r.ms = 5;
        r.avgMs = 5;
        r.verifiedAt = r.checkedAt = epoch();
        db.put("proxy:" + r.url, r.json());
        SupplyHooks hooks{[](std::function<void()>) {}, [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, dir.string(), hooks);
        SupplyConfig config;
        config.policy.admission = Admission::AnyPassing;
        config.policy.protocols = {"http"};
        config.policy.freshMs = 80;
        config.checkConcurrency = 1;
        config.fetchConcurrency = 1;
        config.maxEntries = 100;
        config.sourceBytes = 1024 * 1024;
        supply.configure(config);
        CHECK(supply.views().size() == 1 && supply.views()[0].state == ProxyState::Usable);
        CHECK(supply.snapshot()["usable"] == 1);
        CHECK(!supply.hasCandidates());
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        CHECK(supply.hasCandidates());
        CHECK(supply.views()[0].state == ProxyState::Stale);
        CHECK(supply.snapshot()["usable"] == 0 && supply.snapshot()["byState"]["stale"] == 1);
        supply.trafficFailure(r.url, 1, 30);
        CHECK(supply.snapshot()["byState"]["cooling"] == 1);
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        CHECK(supply.snapshot()["byState"]["stale"] == 1);
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

void largeInventoryIndexes() {
    World w;
    auto &fleet = w.add(2);
    std::vector<ProxyView> supply;
    supply.reserve(300);
    for (int i = 0; i < 300; ++i) {
        ProxyView view;
        view.url = "http://10.0.0." + std::to_string(i + 1) + ":80";
        view.protocol = "http";
        view.state = i < 250 ? ProxyState::Blocked : ProxyState::Usable;
        view.checkedAt = 100 + i;
        supply.push_back(std::move(view));
    }
    bindProxies(w.fleets, supply, defaults());
    CHECK(fleet.members[0].proxy == supply[250].url && fleet.members[1].proxy == supply[251].url);
    fleet.members[0].verified = fleet.members[1].verified = true;
    const auto routes = allRoutes(w.fleets, supply);
    CHECK(routes.at(fleet.members[0].id) == std::vector<std::string>{supply[250].url});
    CHECK(routes.at(fleet.members[1].id) == std::vector<std::string>{supply[251].url});
    supply[250].state = ProxyState::Cooling;
    replaceMembers(w.fleets, supply, {{}, {}, epoch()}, defaults());
    const auto *successor = successorOf(fleet, fleet.members[0].id);
    CHECK(successor != nullptr && successor->standby && successor->proxy == supply[252].url);
}

void memberIndexLookups() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-member-index-" + uid());
    std::filesystem::create_directories(dir);
    {
        Database db((dir / "state.db").string());
        SupplyHooks supplyHooks{[](std::function<void()>) {}, [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, dir.string(), supplyHooks);
        SupplyConfig supplyConfig;
        supplyConfig.policy.admission = Admission::AnyPassing;
        supplyConfig.policy.protocols = {"http"};
        supplyConfig.policy.freshMs = 60000;
        supplyConfig.checkConcurrency = 1;
        supplyConfig.fetchConcurrency = 1;
        supplyConfig.maxEntries = 100;
        supplyConfig.sourceBytes = 1024 * 1024;
        supply.configure(supplyConfig);
        ReconcilerHooks hooks{[](std::function<void()>) {}, [](std::string, std::string, J) {},
                              [](std::string, std::string, std::string, std::string, std::string) {},
                              [](std::function<void(bool)> done) { done(true); }};
        Reconciler reconciler(db, supply, "http://127.0.0.1:1/bridge", hooks);
        ReconcilerConfig config;
        config.defaults = defaults();
        config.intervalMs = 60000;
        config.backoffMs = 1000;
        config.backoffMaxMs = 10000;
        config.applyTimeoutMs = 1000;
        config.routerTimeoutMs = 1000;
        config.latencySamples = 10;
        reconciler.configure(config);

        FleetState first;
        first.fleet = parseFleet(fleetBody(2), defaults());
        first.credential = newRelayCredential();
        syncMembers(first);
        first.members[0].verified = true;
        reconciler.adopt(first);
        FleetState second;
        J body = fleetBody(2, "round-robin");
        body["id"] = "f2";
        body["name"] = "Other";
        second.fleet = parseFleet(body, defaults());
        second.credential = newRelayCredential();
        syncMembers(second);
        reconciler.adopt(second);

        const auto firstRef = reconciler.find(first.members[0].id);
        CHECK(firstRef && firstRef.fleet == reconciler.fleet("f1") && firstRef.member == &firstRef.fleet->members[0]);
        const auto secondRef = reconciler.find(second.members[1].id);
        CHECK(secondRef && secondRef.fleet == reconciler.fleet("f2") && secondRef.member->id == second.members[1].id);

        reconciler.outcome(first.members[0].id, answered(200));
        CHECK(reconciler.fleet("f1")->members[0].health.requests == 1);
        reconciler.used(second.members[0].id, "http://10.0.0.9:80");
        CHECK(reconciler.fleet("f2")->members[0].proxy == "http://10.0.0.9:80");

        FleetState third;
        J thirdBody = fleetBody(1);
        thirdBody["id"] = "f3";
        thirdBody["name"] = "Third";
        third.fleet = parseFleet(thirdBody, defaults());
        third.credential = newRelayCredential();
        syncMembers(third);
        reconciler.adopt(third);
        CHECK(reconciler.find(third.members[0].id).member != nullptr);

        reconciler.retry("f1");
        CHECK(reconciler.find(first.members[0].id).member != nullptr);
        reconciler.remove("f2");
        CHECK(!reconciler.find(second.members[0].id));
        reconciler.stop();
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

void routeCache() {
    World w;
    auto &fleet = w.add(2, "round-robin");
    auto supply = proxies(3);
    bindProxies(w.fleets, supply, defaults());
    auto routes = allRoutes(w.fleets, supply);
    CHECK(routes.at(fleet.members[0].id).size() == 3);
    CHECK(routes.at(fleet.members[0].id) == routesFor(w.fleets, fleet, fleet.members[0], supply));
    // An exclusive fleet's binding is not offered to a per-request fleet.
    FleetState exclusive;
    exclusive.fleet = parseFleet(fleetBody(1, "exclusive"), defaults());
    exclusive.fleet.id = "f2";
    exclusive.fleet.name = "Other";
    exclusive.credential = newRelayCredential();
    syncMembers(exclusive);
    exclusive.members[0].proxy = supply[0].url;
    w.fleets["f2"] = exclusive;
    routes = allRoutes(w.fleets, supply);
    const auto &shared = routes.at(fleet.members[0].id);
    CHECK(shared.size() == 2);
    CHECK(std::find(shared.begin(), shared.end(), supply[0].url) == shared.end());
    CHECK(routes.at(exclusive.members[0].id) == std::vector<std::string>{supply[0].url});
    // A bound member keeps only its own proxy; an unbound one gets none.
    fleet.fleet.proxyMode = "sticky";
    fleet.members[0].proxy = supply[1].url;
    fleet.members[1].proxy.clear();
    routes = allRoutes(w.fleets, supply);
    CHECK(routes.at(fleet.members[0].id) == std::vector<std::string>{supply[1].url});
    CHECK(routes.at(fleet.members[1].id).empty());
}

void coreHelpers() {
    const Headers headers = {{"Content-Type", "application/json"}, {"X-AnyDrip-Trace", "abc"}};
    CHECK(header(headers, "content-type") == "application/json");
    CHECK(header(headers, "x-anydrip-trace") == "abc");
    CHECK(header(headers, "missing").empty());
    CHECK(uid() != uid());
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
    body["recovery"] = {{"maxReplacementsPerHour", 1000}, {"maxProbeAttemptsPerHour", 1000}};
    const auto wide = parseFleet(body, defaults());
    CHECK(wide.recovery(defaults()).maxReplacementsPerHour == 1000);
    CHECK(wide.recovery(defaults()).maxProbeAttemptsPerHour == 1000);
    body = fleetBody(1);
    body["recovery"] = {{"maxReplacementsPerHour", 1001}};
    CHECK(rejects(body, "recovery.maxReplacementsPerHour"));
    body = fleetBody(1);
    body["upstream"]["keyEnv"] = "ANYDRIP_KEY_LAB_{n}";
    CHECK(memberKeyEnv(parseFleet(body, defaults()), 7) == "ANYDRIP_KEY_LAB_7");
    // An empty key name declares a service that needs no credential; nothing is looked up.
    body = fleetBody(1);
    body["upstream"]["keyEnv"] = "";
    const auto open = parseFleet(body, defaults());
    CHECK(open.noAuth() && memberKeyEnv(open, 3).empty());
    // A member must reach the AI service, never this app's own 9Router or bridge.
    auto loopRejects = [&](const std::string &baseUrl) {
        J candidate = fleetBody(1);
        candidate["upstream"]["baseUrl"] = baseUrl;
        try {
            checkUpstream(parseFleet(candidate, defaults()), "http://127.0.0.1:20128", "http://127.0.0.1:20150/bridge",
                          "http://127.0.0.1:20148");
        } catch (const ApiError &error) {
            return error.field == "upstream.baseUrl";
        }
        return false;
    };
    CHECK(loopRejects("http://127.0.0.1:20128/v1"));
    CHECK(loopRejects("http://localhost:20128/v1"));
    CHECK(loopRejects("http://127.0.0.1:20150/bridge/f1/v1"));
    CHECK(loopRejects("http://127.0.0.1:20148/v1"));
    CHECK(!loopRejects("https://opencode.ai/zen/v1"));
}
void routesUseIndex() {
    World w;
    auto &fleet = w.add(2);
    auto supply = proxies(4);
    bindProxies(w.fleets, supply, defaults());
    std::map<std::string, const ProxyView *> index;
    for (const auto &view : supply)
        index[view.url] = &view;
    for (const auto &member : fleet.members) {
        const auto plain = routesFor(w.fleets, fleet, member, supply);
        const auto indexed = routesFor(w.fleets, fleet, member, supply, &index);
        CHECK(plain == indexed && indexed.size() == 1 && indexed[0] == member.proxy);
    }
    supply[0].state = ProxyState::Quarantine;
    const auto &first = fleet.members[0];
    CHECK(routesFor(w.fleets, fleet, first, supply, &index) == routesFor(w.fleets, fleet, first, supply));
    CHECK(routesFor(w.fleets, fleet, first, supply, &index).empty());
    // A protocol the fleet does not allow is excluded from every route path.
    fleet.fleet.protocols = {"https"};
    for (const auto &member : fleet.members) {
        CHECK(routesFor(w.fleets, fleet, member, supply, &index).empty());
        CHECK(routesFor(w.fleets, fleet, member, supply).empty());
        CHECK(allRoutes(w.fleets, supply).at(member.id).empty());
    }
    fleet.fleet.protocols.clear();
}

void nativeProviderPool() {
    World w;
    auto &state = w.fleets["f1"];
    state.fleet = parseFleet({{"id", "f1"},
                              {"name", "oc"},
                              {"count", 2},
                              {"upstream", {{"baseUrl", "https://opencode.ai/zen/v1"}, {"keyEnv", ""},
                                            {"models", J::array({"deepseek-v4.1-flash-free"})}}},
                              {"proxy", {{"mode", "exclusive"}}}},
                             defaults());
    state.credential = newRelayCredential();
    syncMembers(state);
    bindProxies(w.fleets, proxies(2), defaults());
    CHECK(bound(state).size() == 2);

    const auto first = w.plan();
    CHECK(first.actions.size() == 1 && first.actions[0].kind == Kind::CreateProxyPool);
    CHECK(first.actions[0].body["name"] == "oc");
    CHECK(first.actions[0].body["proxyUrl"] == "http://fleet-f1:" + state.credential + "@127.0.0.1:1");
    CHECK(first.actions[0].body["type"] == "http" && first.actions[0].body["strictProxy"] == true);
    CHECK(w.router.state.nodes.empty() && w.router.state.connections.empty());
    w.router.apply(first.actions[0]);
    const auto poolId = w.router.state.proxyPools[0]["id"].get<std::string>();

    const auto second = w.plan();
    CHECK(second.actions.size() == 1 && second.actions[0].kind == Kind::UpdateSettings);
    CHECK(second.actions[0].body["providerStrategies"]["opencode"]["proxyPoolId"] == poolId);
    CHECK(state.proxyPoolId == poolId);
    w.router.apply(second.actions[0]);

    const auto third = w.plan();
    CHECK(third.actions.empty() && third.ready.contains("f1") && third.provisioned.contains("f1"));
    CHECK(w.router.state.nodes.empty() && w.router.state.connections.empty());
    CHECK(w.router.state.proxyPools.size() == 1);
    CHECK(w.router.state.settings["providerStrategies"]["opencode"]["proxyPoolId"] == poolId);

    // A credential change rewrites the pool URL.
    state.credential = newRelayCredential();
    const auto rotated = w.plan();
    CHECK(rotated.actions.size() == 1 && rotated.actions[0].kind == Kind::UpdateProxyPool);
    CHECK(rotated.actions[0].body["proxyUrl"] == "http://fleet-f1:" + state.credential + "@127.0.0.1:1");
    w.router.apply(rotated.actions[0]);
    CHECK(w.plan().actions.empty());

    // Removal deletes the pool and clears the provider strategy.
    state.removing = true;
    const auto removing = w.plan();
    CHECK(removing.actions.size() == 2);
    CHECK(std::any_of(removing.actions.begin(), removing.actions.end(),
                      [](const RouterAction &a) { return a.kind == Kind::DeleteProxyPool; }));
    CHECK(std::any_of(removing.actions.begin(), removing.actions.end(),
                      [](const RouterAction &a) { return a.kind == Kind::UpdateSettings; }));
    for (const auto &action : removing.actions)
        w.router.apply(action);
    const auto gone = w.plan();
    CHECK(gone.removed.contains("f1"));
    CHECK(w.router.state.proxyPools.empty());
    CHECK(!w.router.state.settings["providerStrategies"].contains("opencode"));
}

SupplyConfig reconcilerSupplyConfig() {
    SupplyConfig config;
    config.policy.admission = Admission::AnyPassing;
    config.policy.protocols = {"http"};
    config.policy.freshMs = 60000;
    config.checkConcurrency = 1;
    config.fetchConcurrency = 1;
    config.maxEntries = 100;
    config.sourceBytes = 1024 * 1024;
    return config;
}

void configureReconciler(Reconciler &reconciler, const std::string &routerUrl) {
    ReconcilerConfig config;
    config.defaults = defaults();
    config.routerUrl = routerUrl;
    config.intervalMs = 60000;
    config.backoffMs = 1000;
    config.backoffMaxMs = 10000;
    config.verifyMs = 0;
    config.applyTimeoutMs = 1000;
    config.routerTimeoutMs = 1000;
    config.latencySamples = 10;
    reconciler.configure(config);
}

// A shielded setup failure on an intermediate candidate must be ignored exactly like the same
// failure on the final candidate, instead of being blamed as a provider failure.
void failoverBlameKeepsSetupEvidence() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-failover-blame-" + uid());
    std::filesystem::create_directories(dir);
    {
        Database db((dir / "state.db").string());
        ProxyRecord seeded;
        seeded.url = "http://10.0.0.1:80";
        seeded.allowed = true;
        seeded.total = 1;
        seeded.passed = 1;
        seeded.ms = 5;
        seeded.avgMs = 5;
        seeded.verifiedAt = seeded.checkedAt = epoch();
        db.put("proxy:" + seeded.url, seeded.json());
        SupplyHooks supplyHooks{[](std::function<void()>) {}, [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, dir.string(), supplyHooks);
        supply.configure(reconcilerSupplyConfig());
        ReconcilerHooks hooks{[](std::function<void()>) {}, [](std::string, std::string, J) {},
                              [](std::string, std::string, std::string, std::string, std::string) {},
                              [](std::function<void(bool)> done) { done(true); }};
        Reconciler reconciler(db, supply, "http://127.0.0.1:1/bridge", hooks);
        configureReconciler(reconciler, "http://127.0.0.1:1");
        FleetState state;
        state.fleet = parseFleet(fleetBody(2, "direct"), defaults());
        state.credential = newRelayCredential();
        syncMembers(state);
        state.members[0].verified = state.members[1].verified = true;
        const auto firstId = state.members[0].id;
        const auto secondId = state.members[1].id;
        reconciler.adopt(state);

        OutputOutcome outcome = answered(200);
        outcome.member = secondId;
        outcome.fleet = "f1";
        outcome.proxy = "http://10.0.0.2:80";
        outcome.attempts = 2;
        OutputAttempt failed;
        failed.member = firstId;
        failed.proxy = "http://10.0.0.1:80";
        failed.error = "timeout";
        failed.status = 504;
        failed.shielded = true;
        failed.established = false;
        OutputAttempt served;
        served.member = secondId;
        served.proxy = "http://10.0.0.2:80";
        served.status = 200;
        served.shielded = true;
        served.established = true;
        outcome.tries = {failed, served};
        reconciler.outcome(secondId, outcome);
        const auto *first = reconciler.find(firstId).member;
        CHECK(first && first->health.requests == 0 && first->health.failures == 0 &&
              first->health.circuit == "closed");
        const auto *second = reconciler.find(secondId).member;
        CHECK(second && second->health.requests == 1 && second->health.failures == 0);

        // A failure after the request left is still blamed on the member that owned it.
        OutputOutcome reset = answered(200);
        reset.member = secondId;
        reset.fleet = "f1";
        reset.proxy = "http://10.0.0.2:80";
        reset.attempts = 2;
        failed.error = "reset";
        failed.status = 502;
        failed.established = true;
        reset.tries = {failed, served};
        reconciler.outcome(secondId, reset);
        first = reconciler.find(firstId).member;
        CHECK(first && first->health.requests == 1 && first->health.failures == 1);

        // A proxy failure on an intermediate attempt is still a proxy failure, not a provider error.
        OutputOutcome proxied = answered(200);
        proxied.member = secondId;
        proxied.fleet = "f1";
        proxied.proxy = "http://10.0.0.2:80";
        proxied.attempts = 2;
        failed.error = "connect";
        failed.status = 502;
        failed.established = true;
        failed.proxyFailure = true;
        proxied.tries = {failed, served};
        reconciler.outcome(secondId, proxied);
        reconciler.outcome(secondId, proxied);
        const auto views = supply.views();
        const auto proxy = std::find_if(views.begin(), views.end(),
                                        [](const ProxyView &v) { return v.url == "http://10.0.0.1:80"; });
        CHECK(proxy != views.end() && proxy->state == ProxyState::Cooling);
        reconciler.stop();
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// Failure counters are batched into the next local pass instead of one synchronous save per call.
void failureCountersPersistOnLocalPass() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-failure-persist-" + uid());
    std::filesystem::create_directories(dir);
    {
        Database db((dir / "state.db").string());
        SupplyHooks supplyHooks{[](std::function<void()>) {}, [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, dir.string(), supplyHooks);
        supply.configure(reconcilerSupplyConfig());
        ReconcilerHooks hooks{[](std::function<void()>) {}, [](std::string, std::string, J) {},
                              [](std::string, std::string, std::string, std::string, std::string) {},
                              [](std::function<void(bool)> done) { done(true); }};
        Reconciler reconciler(db, supply, "http://127.0.0.1:1/bridge", hooks);
        configureReconciler(reconciler, "http://127.0.0.1:1");
        FleetState state;
        state.fleet = parseFleet(fleetBody(1, "direct"), defaults());
        state.credential = newRelayCredential();
        syncMembers(state);
        state.members[0].verified = true;
        const auto id = state.members[0].id;
        reconciler.adopt(state);
        auto storedRequests = [&] {
            const J row = db.get("fleet:f1", nullptr);
            return row.is_null() ? -1 : row["members"][0]["health"]["requests"].get<int>();
        };
        CHECK(storedRequests() == 0);
        reconciler.outcome(id, answered(503));
        CHECK(reconciler.find(id).member->health.requests == 1);
        CHECK(storedRequests() == 0); // batched, not a synchronous write per failure
        reconciler.refresh();
        CHECK(storedRequests() == 1);
        reconciler.stop();
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// A rejected request (4xx) says nothing about the provider's health, but it is still traffic:
// its counters must reach the store on the next local pass like any other outcome.
void ignoredOutcomeCountersPersist() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-ignored-persist-" + uid());
    std::filesystem::create_directories(dir);
    {
        Database db((dir / "state.db").string());
        SupplyHooks supplyHooks{[](std::function<void()>) {}, [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, dir.string(), supplyHooks);
        supply.configure(reconcilerSupplyConfig());
        ReconcilerHooks hooks{[](std::function<void()>) {}, [](std::string, std::string, J) {},
                              [](std::string, std::string, std::string, std::string, std::string) {},
                              [](std::function<void(bool)> done) { done(true); }};
        Reconciler reconciler(db, supply, "http://127.0.0.1:1/bridge", hooks);
        configureReconciler(reconciler, "http://127.0.0.1:1");
        FleetState state;
        state.fleet = parseFleet(fleetBody(1, "direct"), defaults());
        state.credential = newRelayCredential();
        syncMembers(state);
        state.members[0].verified = true;
        const auto id = state.members[0].id;
        reconciler.adopt(state);
        auto stored = [&] {
            const J row = db.get("fleet:f1", nullptr);
            if (row.is_null())
                return std::pair<int, int>{-1, -1};
            const auto &health = row["members"][0]["health"];
            return std::pair<int, int>{health["requests"].get<int>(), health["failures"].get<int>()};
        };
        CHECK((stored() == std::pair<int, int>{0, 0}));
        reconciler.outcome(id, answered(400));
        CHECK(reconciler.find(id).member->health.requests == 1);
        CHECK(reconciler.find(id).member->health.failures == 1);
        CHECK(reconciler.find(id).member->health.circuit == "closed");
        CHECK((stored() == std::pair<int, int>{0, 0})); // batched, not a synchronous write
        reconciler.refresh();
        CHECK((stored() == std::pair<int, int>{1, 1}));
        reconciler.stop();
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// A failover's total time includes the failed attempt; the final member's latency sample must be
// its own attempt, or a healthy member gets misranked as slow.
void failoverLatencySample() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-failover-latency-" + uid());
    std::filesystem::create_directories(dir);
    {
        Database db((dir / "state.db").string());
        SupplyHooks supplyHooks{[](std::function<void()>) {}, [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, dir.string(), supplyHooks);
        supply.configure(reconcilerSupplyConfig());
        ReconcilerHooks hooks{[](std::function<void()>) {}, [](std::string, std::string, J) {},
                              [](std::string, std::string, std::string, std::string, std::string) {},
                              [](std::function<void(bool)> done) { done(true); }};
        Reconciler reconciler(db, supply, "http://127.0.0.1:1/bridge", hooks);
        configureReconciler(reconciler, "http://127.0.0.1:1");
        FleetState state;
        state.fleet = parseFleet(fleetBody(2, "direct"), defaults());
        state.credential = newRelayCredential();
        syncMembers(state);
        for (auto &member : state.members)
            member.verified = true;
        const auto slow = state.members[0].id;
        const auto healthy = state.members[1].id;
        reconciler.adopt(state);
        OutputOutcome result;
        result.fleet = "f1";
        result.member = healthy;
        result.status = 200;
        result.ms = 520;
        result.tries = {{slow, "", "timeout", 0, 500, 0, false, false, false},
                        {healthy, "", "", 200, 20, 0, false, true, false}};
        reconciler.outcome(healthy, result);
        CHECK(reconciler.latency(healthy) == 20.0);
        CHECK(reconciler.latency(slow) == 0.0);
        CHECK(reconciler.find(slow).member->health.failures == 1);
        CHECK(reconciler.find(healthy).member->health.failures == 0);
        reconciler.stop();
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// A probe rejected by the bridge before any upstream call must shorten the verify pause, and
// member probes must still be scheduled while 9Router observe is failing.
void probeRejectionRetriesSoon() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-probe-retry-" + uid());
    std::filesystem::create_directories(dir);
    {
        const std::string bridgeBase = "http://127.0.0.1:1/bridge";
        const J node = {{"id", "n1"}, {"name", "Lab"}, {"prefix", "Lab"}, {"type", "openai-compatible"},
                        {"baseUrl", bridgeBase + "/f1/v1"}, {"apiType", "chat"}};
        const J connection = {{"id", "c1"}, {"provider", "n1"}, {"name", "Lab"}, {"isActive", true},
                              {"connectionProxyEnabled", false},
                              {"providerSpecificData", {{"prefix", "Lab"}, {"baseUrl", bridgeBase + "/f1/v1"},
                                                        {"nodeName", "Lab"}, {"apiType", "chat"}}}};
        LocalRouterFixture router(dump(J{{"nodes", J::array({node})}}),
                                  dump(J{{"connections", J::array({connection})}}));
        Database db((dir / "state.db").string());
        JobQueue queue;
        SupplyHooks supplyHooks{[&](std::function<void()> job) { queue.post(std::move(job)); },
                                [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, dir.string(), supplyHooks);
        supply.configure(reconcilerSupplyConfig());
        std::atomic<int> probes{0};
        std::string probedMember;
        ReconcilerHooks hooks{[&](std::function<void()> job) { queue.post(std::move(job)); },
                              [](std::string, std::string, J) {},
                              [&](std::string, std::string member, std::string, std::string, std::string) {
                                  probedMember = member;
                                  ++probes;
                              },
                              [](std::function<void(bool)> done) { done(true); }};
        Reconciler reconciler(db, supply, bridgeBase, hooks);
        configureReconciler(reconciler, "http://127.0.0.1:" + std::to_string(router.port));
        FleetState state;
        state.fleet = parseFleet(fleetBody(1, "direct"), defaults());
        state.credential = newRelayCredential();
        syncMembers(state);
        state.members[0].verified = true;
        Member successor = newMember(1);
        successor.standby = true;
        successor.replaces = state.members[0].id;
        const auto successorId = successor.id;
        state.members.push_back(std::move(successor));
        reconciler.adopt(state);
        reconciler.pulse();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (std::chrono::steady_clock::now() < deadline && probes.load() == 0) {
            queue.drain();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(probes.load() == 1 && probedMember == successorId);

        router.fail = true;
        OutputOutcome rejected = answered(503, "provider_unavailable");
        rejected.fleet = "f1";
        rejected.member = successorId;
        rejected.established = false;
        reconciler.outcome(successorId, rejected);
        const auto retryDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3500);
        while (std::chrono::steady_clock::now() < retryDeadline && probes.load() < 2) {
            reconciler.pulse();
            queue.drain();
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        CHECK(probes.load() == 2 && probedMember == successorId);
        reconciler.stop();
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// A slow probe that outlives providerPauseSec must not be duplicated by the next pulse.
void slowProbeNotDuplicated() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-probe-dup-" + uid());
    std::filesystem::create_directories(dir);
    {
        const std::string bridgeBase = "http://127.0.0.1:1/bridge";
        const J node = {{"id", "n1"}, {"name", "Lab"}, {"prefix", "Lab"}, {"type", "openai-compatible"},
                        {"baseUrl", bridgeBase + "/f1/v1"}, {"apiType", "chat"}};
        const J connection = {{"id", "c1"}, {"provider", "n1"}, {"name", "Lab"}, {"isActive", true},
                              {"connectionProxyEnabled", false},
                              {"providerSpecificData", {{"prefix", "Lab"}, {"baseUrl", bridgeBase + "/f1/v1"},
                                                        {"nodeName", "Lab"}, {"apiType", "chat"}}}};
        LocalRouterFixture router(dump(J{{"nodes", J::array({node})}}),
                                  dump(J{{"connections", J::array({connection})}}));
        Database db((dir / "state.db").string());
        JobQueue queue;
        SupplyHooks supplyHooks{[&](std::function<void()> job) { queue.post(std::move(job)); },
                                [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, dir.string(), supplyHooks);
        supply.configure(reconcilerSupplyConfig());
        std::atomic<int> probes{0};
        std::string probedMember;
        ReconcilerHooks hooks{[&](std::function<void()> job) { queue.post(std::move(job)); },
                              [](std::string, std::string, J) {},
                              [&](std::string, std::string member, std::string, std::string, std::string) {
                                  probedMember = member;
                                  ++probes;
                              },
                              [](std::function<void(bool)> done) { done(true); }};
        Reconciler reconciler(db, supply, bridgeBase, hooks);
        configureReconciler(reconciler, "http://127.0.0.1:" + std::to_string(router.port));
        FleetState state;
        state.fleet = parseFleet(fleetBody(1, "direct"), defaults());
        state.fleet.recoveryOverrides["providerPauseSec"] = 1;
        state.credential = newRelayCredential();
        syncMembers(state);
        const auto memberId = state.members[0].id;
        reconciler.adopt(state);
        reconciler.pulse();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (std::chrono::steady_clock::now() < deadline && probes.load() == 0) {
            queue.drain();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(probes.load() == 1 && probedMember == memberId);
        // The probe hook never completes; let the pause expire and pulse again.
        std::this_thread::sleep_for(std::chrono::milliseconds(1100));
        for (int i = 0; i < 3; ++i) {
            reconciler.pulse();
            queue.drain();
        }
        CHECK(probes.load() == 1);
        // Retry clears the in-flight marker and allows a fresh probe.
        reconciler.retry("f1");
        reconciler.pulse();
        const auto retryDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (std::chrono::steady_clock::now() < retryDeadline && probes.load() < 2) {
            queue.drain();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(probes.load() == 2 && probedMember == memberId);
        reconciler.stop();
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// Ordinary success updates counters and latency but does not force an immediate local pass.
void successOutcomeDoesNotForceLocalPass() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-success-local-" + uid());
    std::filesystem::create_directories(dir);
    {
        Database db((dir / "state.db").string());
        SupplyHooks supplyHooks{[](std::function<void()>) {}, [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, dir.string(), supplyHooks);
        supply.configure(reconcilerSupplyConfig());
        ReconcilerHooks hooks{[](std::function<void()>) {}, [](std::string, std::string, J) {},
                              [](std::string, std::string, std::string, std::string, std::string) {},
                              [](std::function<void(bool)> done) { done(true); }};
        Reconciler reconciler(db, supply, "http://127.0.0.1:1/bridge", hooks);
        configureReconciler(reconciler, "http://127.0.0.1:1");
        FleetState state;
        state.fleet = parseFleet(fleetBody(1, "direct"), defaults());
        state.credential = newRelayCredential();
        syncMembers(state);
        state.members[0].verified = true;
        const auto id = state.members[0].id;
        reconciler.adopt(state);
        reconciler.refresh();
        supply.setNeed(5);
        CHECK(supply.snapshot()["demand"] == 5);
        OutputOutcome ok = answered(200);
        ok.fleet = "f1";
        ok.member = id;
        ok.proxy.clear();
        reconciler.outcome(id, ok);
        reconciler.kick();
        CHECK(supply.snapshot()["demand"] == 5); // no local pass ran
        supply.setNeed(5);
        OutputOutcome failure = answered(503, "connect");
        failure.fleet = "f1";
        failure.member = id;
        failure.proxy.clear();
        reconciler.outcome(id, failure);
        reconciler.kick();
        CHECK(supply.snapshot()["demand"] == 0); // a provider failure still runs the local pass
        reconciler.stop();
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// Check results are batched into the next pulse or stop, and recheckMany marks a whole batch due.
void supplyBatchesPersistenceAndRechecks() {
    const auto root = std::filesystem::temp_directory_path() / ("anydrip-supply-batch-" + uid());
    std::filesystem::create_directories(root);
    {
        TransportConfig transport;
        transport.sourceBytes = 1024 * 1024;
        configureTransport(transport);
        LocalHttpFixture p1("HTTP/1.1 204 No Content", ""), p2("HTTP/1.1 204 No Content", ""),
            p3("HTTP/1.1 204 No Content", "");
        Database db((root / "batch.db").string());
        const std::vector<std::string> urls = {
            "http://127.0.0.1:" + std::to_string(p1.port),
            "http://127.0.0.1:" + std::to_string(p2.port),
            "http://127.0.0.1:" + std::to_string(p3.port),
        };
        for (const auto &url : urls) {
            ProxyRecord r;
            r.url = url;
            r.allowed = true;
            r.total = 1;
            r.passed = 1;
            r.ms = 5;
            r.avgMs = 5;
            r.verifiedAt = r.checkedAt = epoch() - 1000;
            db.put("proxy:" + url, r.json());
        }
        JobQueue queue;
        SupplyHooks hooks{[&](std::function<void()> job) { queue.post(std::move(job)); },
                          [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, root.string(), hooks);
        SupplyConfig config;
        config.policy.admission = Admission::AnyPassing;
        config.policy.protocols = {"http"};
        config.policy.freshMs = 60000;
        config.policy.quarantineAfter = 3;
        config.policy.recoveryWins = 1;
        config.probeUrl = "http://127.0.0.1:1/probe";
        config.checkConcurrency = 1;
        config.checkBatch = 10;
        config.probeTimeoutMs = 2000;
        config.recheckMs = 0;
        config.backoffMs = 100;
        config.backoffMaxMs = 1000;
        config.reserve = 0;
        config.maxEntries = 100;
        config.sourceBytes = 1024 * 1024;
        config.fetchConcurrency = 1;
        config.fetchTimeoutMs = 1000;
        config.sourceRefreshMs = 0;
        supply.configure(config);
        supply.setNeed(3);
        auto drainChecks = [&] {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (std::chrono::steady_clock::now() < deadline) {
                queue.drain();
                if (supply.snapshot()["checking"] == 0 && !supply.hasCandidates())
                    return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return false;
        };
        const Tick first = epoch();
        supply.recheckMany(urls);
        CHECK(supply.snapshot()["checking"] == 1);
        CHECK(supply.hasCandidates());
        CHECK(drainChecks());
        CHECK(db.get("proxy:" + urls[0]).value("checkedAt", Tick(0)) < first); // batched, not per check
        supply.pulse();
        const auto flushDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (std::chrono::steady_clock::now() < flushDeadline &&
               db.get("proxy:" + urls[0]).value("checkedAt", Tick(0)) < first)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK(db.get("proxy:" + urls[0]).value("checkedAt", Tick(0)) >= first);
        const Tick second = epoch();
        supply.recheckMany(urls);
        CHECK(drainChecks());
        supply.stop(); // stop flushes the remaining batch synchronously
        CHECK(db.get("proxy:" + urls[0]).value("checkedAt", Tick(0)) >= second);
    }
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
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
    refusalReplacementRecordsReason();
    refusedSuccessorIsReplaced();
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
    coreHelpers();
    supplyViews();
    supplyQueriesAndCaches();
    supplyCacheExpiry();
    largeInventoryIndexes();
    memberIndexLookups();
    routeCache();
    fleetInput();
    routesUseIndex();
    zeroProbeAttemptsBlocksSuccessors();
    refusedSuccessorIsNeverPromoted();
    refusedMembersAreNotAGroupOutage();
    rateLimitWaitExtends();
    proxyNeedCountsStandbySuccessors();
    supplyScheduling();
    supplyRateLimitedView();
    providerCheckRotatesSessionOn429();
    providerCheckWithoutFreshSessionDoesNotRetry();
    providerCheckCoolingLifecycle();
    providerRefusalsAreClassifiedByBody();
    cooledProxyRechecksAndRecovers();
    trustedLoopbackSourceChanges();
    reconcilerProviderProbeFollowsFleetChanges();
    retryAndSaveResetMemberProof();
    removedMemberFailureStillCoolsProxy();
    staleVerifyScheduleDoesNotSpin();
    failoverBlameKeepsSetupEvidence();
    failureCountersPersistOnLocalPass();
    ignoredOutcomeCountersPersist();
    failoverLatencySample();
    probeRejectionRetriesSoon();
    slowProbeNotDuplicated();
    successOutcomeDoesNotForceLocalPass();
    supplyBatchesPersistenceAndRechecks();
    nativeProviderPool();
    std::cout << "control checks passed\n";
}
