#pragma once
// Member lifecycle: replacement of broken members, and what must never trigger it.
#include "control_world.hpp"
#include "anydrip/control/reconciler.hpp"
#include "anydrip/network/opencode_tls.hpp"
#include "anydrip/network/transport.hpp"
#include "anydrip/proxy/endpoint.hpp"
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>

namespace {
// Reads one HTTP request, body included, so closing the socket never resets the reply.
std::string readRequest(asio::ip::tcp::socket &socket, asio::error_code &ec) {
    std::string request;
    char buffer[4096];
    while (request.find("\r\n\r\n") == std::string::npos) {
        const auto n = socket.read_some(asio::buffer(buffer), ec);
        if (ec)
            return request;
        request.append(buffer, n);
    }
    const auto headerEnd = request.find("\r\n\r\n") + 4;
    std::size_t length = 0;
    const auto head = lower(request.substr(0, headerEnd));
    if (const auto at = head.find("content-length:"); at != std::string::npos) {
        const auto start = at + 15;
        length = std::size_t(number(head.substr(start, head.find("\r\n", start) - start)));
    }
    while (request.size() < headerEnd + length) {
        const auto n = socket.read_some(asio::buffer(buffer), ec);
        if (ec)
            break;
        request.append(buffer, n);
    }
    return request;
}

// Jobs posted back to the owning thread by a Supply or Reconciler worker.
struct JobQueue {
    std::mutex mutex;
    std::deque<std::function<void()>> jobs;
    void post(std::function<void()> job) {
        std::lock_guard<std::mutex> lock(mutex);
        jobs.push_back(std::move(job));
    }
    int drain() {
        std::deque<std::function<void()>> ready;
        {
            std::lock_guard<std::mutex> lock(mutex);
            ready.swap(jobs);
        }
        for (auto &job : ready)
            job();
        return int(ready.size());
    }
};

// Loopback HTTP fixture: answers every request with one fixed status line and body.
class LocalHttpFixture {
  public:
    LocalHttpFixture(std::string statusLine, std::string body, int delayMs = 0)
        : status(std::move(statusLine)), payload(std::move(body)), delay(delayMs),
          acceptor(io, asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0)) {
        port = acceptor.local_endpoint().port();
        worker = std::thread([this] { serve(); });
    }
    ~LocalHttpFixture() {
        stop = true;
        asio::error_code ignored;
        asio::ip::tcp::socket wake(io);
        wake.connect(asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), port), ignored);
        wake.close(ignored);
        if (worker.joinable())
            worker.join();
        acceptor.close(ignored);
    }
    LocalHttpFixture(const LocalHttpFixture &) = delete;
    LocalHttpFixture &operator=(const LocalHttpFixture &) = delete;
    int port = 0;

  private:
    std::string status, payload;
    int delay;
    asio::io_context io;
    asio::ip::tcp::acceptor acceptor;
    std::thread worker;
    std::atomic_bool stop{false};
    void serve() {
        while (!stop) {
            asio::error_code ec;
            asio::ip::tcp::socket socket(io);
            acceptor.accept(socket, ec);
            if (ec || stop)
                return;
            readRequest(socket, ec);
            if (ec || stop)
                continue;
            if (delay > 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(delay));
            const auto reply = status + "\r\nContent-Length: " + std::to_string(payload.size()) +
                               "\r\nConnection: close\r\n\r\n" + payload;
            asio::write(socket, asio::buffer(reply), ec);
            socket.close(ec);
        }
    }
};

// Loopback HTTP fixture with scripted replies and recorded requests. The last reply repeats.
class ScriptedHttpFixture {
  public:
    struct Reply {
        std::string status = "HTTP/1.1 200 OK";
        std::string body;
        std::vector<std::pair<std::string, std::string>> headers;
    };
    explicit ScriptedHttpFixture(std::vector<Reply> replies)
        : script(std::move(replies)),
          acceptor(io, asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0)) {
        port = acceptor.local_endpoint().port();
        worker = std::thread([this] { serve(); });
    }
    ~ScriptedHttpFixture() {
        stop = true;
        asio::error_code ignored;
        asio::ip::tcp::socket wake(io);
        wake.connect(asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), port), ignored);
        wake.close(ignored);
        if (worker.joinable())
            worker.join();
        acceptor.close(ignored);
    }
    ScriptedHttpFixture(const ScriptedHttpFixture &) = delete;
    ScriptedHttpFixture &operator=(const ScriptedHttpFixture &) = delete;
    int port = 0;
    void setReplies(std::vector<Reply> next) {
        std::lock_guard lock(mutex);
        script = std::move(next);
        index = 0;
    }
    std::vector<std::string> seen() const {
        std::lock_guard lock(mutex);
        return requests;
    }

  private:
    mutable std::mutex mutex;
    std::vector<Reply> script;
    std::size_t index = 0;
    std::vector<std::string> requests;
    asio::io_context io;
    asio::ip::tcp::acceptor acceptor;
    std::thread worker;
    std::atomic_bool stop{false};
    void serve() {
        while (!stop) {
            asio::error_code ec;
            asio::ip::tcp::socket socket(io);
            acceptor.accept(socket, ec);
            if (ec || stop)
                return;
            const auto request = readRequest(socket, ec);
            if (ec || stop)
                continue;
            Reply reply;
            {
                std::lock_guard lock(mutex);
                requests.push_back(request);
                if (!script.empty()) {
                    reply = script[std::min(index, script.size() - 1)];
                    if (index + 1 < script.size())
                        ++index;
                }
            }
            std::string head = reply.status + "\r\n";
            for (const auto &[name, value] : reply.headers)
                head += name + ": " + value + "\r\n";
            head += "Content-Length: " + std::to_string(reply.body.size()) + "\r\nConnection: close\r\n\r\n";
            const auto full = head + reply.body;
            asio::write(socket, asio::buffer(full), ec);
            socket.close(ec);
        }
    }
};

std::map<std::string, std::string> requestHeaders(const std::string &request) {
    std::map<std::string, std::string> result;
    const auto end = request.find("\r\n\r\n");
    std::istringstream in(request.substr(0, end == std::string::npos ? request.size() : end));
    std::string line;
    std::getline(in, line);
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const auto colon = line.find(':');
        if (colon == std::string::npos)
            continue;
        result[lower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
    }
    return result;
}

std::string requestBody(const std::string &request) {
    const auto end = request.find("\r\n\r\n");
    return end == std::string::npos ? std::string() : request.substr(end + 4);
}

template <class Predicate>
bool waitSupply(Supply &supply, JobQueue &queue, Predicate done, int ms = 5000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < deadline) {
        queue.drain();
        supply.pulse();
        if (done())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

// Loopback stand-in for 9Router's two observe endpoints.
class LocalRouterFixture {
  public:
    LocalRouterFixture(std::string nodes, std::string connections)
        : nodesJson(std::move(nodes)), connectionsJson(std::move(connections)),
          acceptor(io, asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0)) {
        port = acceptor.local_endpoint().port();
        worker = std::thread([this] { serve(); });
    }
    ~LocalRouterFixture() {
        stop = true;
        asio::error_code ignored;
        asio::ip::tcp::socket wake(io);
        wake.connect(asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), port), ignored);
        wake.close(ignored);
        if (worker.joinable())
            worker.join();
        acceptor.close(ignored);
    }
    LocalRouterFixture(const LocalRouterFixture &) = delete;
    LocalRouterFixture &operator=(const LocalRouterFixture &) = delete;
    int port = 0;
    std::atomic<int> requests{0};
    std::atomic_bool fail{false};

  private:
    std::string nodesJson, connectionsJson;
    asio::io_context io;
    asio::ip::tcp::acceptor acceptor;
    std::thread worker;
    std::atomic_bool stop{false};
    void serve() {
        while (!stop) {
            asio::error_code ec;
            asio::ip::tcp::socket socket(io);
            acceptor.accept(socket, ec);
            if (ec || stop)
                return;
            const auto request = readRequest(socket, ec);
            if (ec || stop)
                continue;
            ++requests;
            const auto &body = request.find("/api/provider-nodes") != std::string::npos ? nodesJson : connectionsJson;
            const auto status = fail.load() ? "HTTP/1.1 500 Internal Server Error" : "HTTP/1.1 200 OK";
            const auto reply = std::string(status) + "\r\nContent-Type: application/json\r\nContent-Length: " +
                               std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
            asio::write(socket, asio::buffer(reply), ec);
            socket.close(ec);
        }
    }
};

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
    const Tick reset = 1000 + msUntilUtcMidnight(1000); // a 429 wait always reaches the UTC reset
    CHECK(health.cause == "rate_limit" && health.frozen() && health.until == reset);
    // The wait resets the trend: late errors never accumulate toward a replacement.
    CHECK(health.consecutive == 0);
    applyOutcome(health, answered(200), recovery, 3000);
    CHECK(health.frozen() && health.until == reset); // a late success does not end it either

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
    const auto refusedId = fleet.members[0].id;
    applyOutcome(fleet.members[0].health, answered(429, "quota", 600'000), recovery, at);
    for (int i = 0; i < 5; ++i)
        applyOutcome(fleet.members[0].health, answered(502), recovery, at + 1);
    // The other member keeps working: the service is fine, so the refusal is not an outage.
    applyOutcome(fleet.members[1].health, answered(200), recovery, at + 1);
    replaceMembers(w.fleets, supply, {{}, {}, at + 2}, defaults());
    // The refusal is replaced whole (a standby successor), but the late 502s neither swap it in
    // nor end the refused member's wait.
    CHECK(fleet.members.size() == 3 && fleet.replacements.empty());
    CHECK(successorOf(fleet, refusedId) != nullptr && successorOf(fleet, refusedId)->standby);
    CHECK(fleet.members[0].health.cause == "rate_limit" && fleet.members[0].health.frozen());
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
    // The refusal is replaced whole at once, but its own wait survives the proxy death.
    const Tick reset = at + msUntilUtcMidnight(at); // the 429 wait reaches the UTC reset
    CHECK(fleet.members.size() == 2 && fleet.members[1].standby &&
          fleet.members[0].health.until == reset);
    expireHealth(fleet.members[0].health, reset - 1);
    CHECK(fleet.members[0].health.frozen());
    expireHealth(fleet.members[0].health, reset);
    replaceMembers(w.fleets, supply, {{}, {}, reset}, defaults());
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
    CHECK(rows[0]["reasonCode"] == "rate_limit" &&
          rows[0]["nextAttemptAt"] == 1000 + msUntilUtcMidnight(1000));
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
    // The successor is created at once with its own proxy: the old member's 429 window belongs to
    // its exit address, not to the fleet, so the pool keeps its size while the old member rests.
    replaceMembers(w.fleets, supply, {{}, {}, at + 1}, defaults());
    const auto *successor = successorOf(fleet, fleet.members[0].id);
    CHECK(successor != nullptr && successor->standby && successor->proxy != fleet.members[0].proxy);
    w.converge(); // provisioned and verified
    CHECK(promote(fleet, w.plan().ready, at + 1, true));
    CHECK(fleet.replacements.size() == 1);
    CHECK(fleet.replacements[0]["reason"] == "rate_limit");
    w.converge(); // the old member is gone
    CHECK(fleet.members.size() == 1);
}

// A refusal replacement records why the member was replaced: auth or rate_limit.
void refusalReplacementRecordsReason() {
    for (const bool rateLimit : {false, true}) {
        World w;
        auto &fleet = w.add(1);
        fleet.fleet.recoveryOverrides["onRefusal"] = "replace";
        auto supply = proxies(3);
        bindProxies(w.fleets, supply, defaults());
        w.converge();
        const Tick at = epoch();
        applyOutcome(fleet.members[0].health,
                     rateLimit ? answered(429, "quota", 600'000) : answered(401, "auth"), defaults().recovery, at);
        replaceMembers(w.fleets, supply, {{}, {}, at + 1}, defaults());
        CHECK(successorOf(fleet, fleet.members[0].id) != nullptr);
        w.converge();
        CHECK(promote(fleet, w.plan().ready, at + 1, true));
        CHECK(fleet.replacements.size() == 1);
        CHECK(fleet.replacements[0]["reason"] == (rateLimit ? "rate_limit" : "auth"));
    }
}

void refusedSuccessorIsReplaced() {
    World w;
    auto &fleet = w.add(1);
    fleet.fleet.recoveryOverrides["onRefusal"] = "replace";
    fleet.fleet.recoveryOverrides["refusalStreakBeforeStop"] = 0;
    fleet.fleet.recoveryOverrides["maxReplacementsPerHour"] = 10;
    fleet.fleet.recoveryOverrides["maxProbeAttemptsPerHour"] = 10;
    auto supply = proxies(4);
    bindProxies(w.fleets, supply, defaults());
    w.converge();
    const auto recovery = defaults().recovery;
    const Tick at = epoch();
    const auto original = fleet.members[0];
    applyOutcome(fleet.members[0].health, answered(429, "quota", 600'000), recovery, at);
    replaceMembers(w.fleets, supply, {{}, {}, at + 1}, defaults());
    const auto *first = successorOf(fleet, original.id);
    CHECK(first != nullptr && first->standby && first->proxy != original.proxy);
    const auto firstId = first->id;
    const auto firstProxy = first->proxy;
    // The successor is refused too: it is dropped and the original gets another way out.
    for (auto &member : fleet.members)
        if (member.id == firstId)
            applyOutcome(member.health, answered(429, "quota", 600'000), recovery, at + 2);
    replaceMembers(w.fleets, supply, {{}, {}, at + 3}, defaults());
    CHECK(successorOf(fleet, original.id) == nullptr);
    replaceMembers(w.fleets, supply, {{}, {}, at + 4}, defaults());
    const auto *second = successorOf(fleet, original.id);
    CHECK(second != nullptr && second->standby && second->id != firstId && second->proxy != firstProxy);
    CHECK(refusalStop(fleet, fleet.fleet.recovery(defaults()), at + 5).is_null());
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

// A zero hourly probe-attempt allowance must block successors even before any attempt was made.
void zeroProbeAttemptsBlocksSuccessors() {
    World w;
    auto &fleet = w.add(1);
    fleet.fleet.recoveryOverrides["maxProbeAttemptsPerHour"] = 0;
    auto supply = proxies(2);
    bindProxies(w.fleets, supply, defaults());
    w.converge();
    supply[0].state = ProxyState::Cooling;
    replaceMembers(w.fleets, supply, {{}, {}, epoch()}, defaults());
    CHECK(fleet.members.size() == 1 && fleet.members[0].failure == "proxy");
    CHECK(successorOf(fleet, fleet.members[0].id) == nullptr);
}

// A standby successor refused upstream is never promoted, even when it was verified before.
void refusedSuccessorIsNeverPromoted() {
    World w;
    auto &fleet = w.add(1);
    fleet.fleet.recoveryOverrides["onRefusal"] = "replace";
    auto supply = proxies(4);
    bindProxies(w.fleets, supply, defaults());
    w.converge();
    const auto recovery = defaults().recovery;
    const Tick at = epoch();
    applyOutcome(fleet.members[0].health, answered(429, "quota", 600'000), recovery, at);
    replaceMembers(w.fleets, supply, {{}, {}, at + 1}, defaults());
    CHECK(fleet.members.size() == 2);
    auto &next = fleet.members[1];
    CHECK(next.standby && next.replaces == fleet.members[0].id);
    next.verified = true;
    applyOutcome(next.health, answered(429, "quota", 600'000), recovery, at + 2);
    CHECK(next.health.frozen());
    CHECK(!promote(fleet, {fleet.fleet.id}, at + 3, true));
    CHECK(successorOf(fleet, fleet.members[0].id) != nullptr);
    CHECK(fleet.replacements.empty());
}

// Refused members are not a group outage: their stale streaks must not block replacement.
void refusedMembersAreNotAGroupOutage() {
    World w;
    auto &fleet = w.add(2);
    fleet.fleet.recoveryOverrides["onRefusal"] = "replace";
    auto supply = proxies(4);
    bindProxies(w.fleets, supply, defaults());
    w.converge();
    const auto recovery = defaults().recovery;
    const Tick at = epoch();
    for (auto &member : fleet.members) {
        member.health.streak = recovery.replaceAfterFailures;
        member.health.streakSince = at - 1000;
        applyOutcome(member.health, answered(429, "quota", 600'000), recovery, at);
    }
    replaceMembers(w.fleets, supply, {{}, {}, at + 1}, defaults());
    CHECK(fleet.members.size() == 4);
    CHECK(successorOf(fleet, fleet.members[0].id) != nullptr);
    CHECK(successorOf(fleet, fleet.members[1].id) != nullptr);
}

// A later rate-limit wait extends the cooldown; a shorter or non-rate-limit answer never shortens it.
void rateLimitWaitExtends() {
    const auto recovery = defaults().recovery;
    MemberHealth health;
    const Tick at = 1'000'000;
    applyOutcome(health, answered(429, "quota", 120'000), recovery, at);
    const Tick reset = at + msUntilUtcMidnight(at); // the 429 wait reaches the UTC reset
    CHECK(health.circuit == "cooldown" && health.cause == "rate_limit" && health.until == reset);
    applyOutcome(health, answered(429, "quota", 600'000), recovery, at + 1);
    CHECK(health.until == reset);
    // After that reset, the next 429 waits for the following one.
    const Tick next = reset + 1;
    applyOutcome(health, answered(429, "quota", 1'000), recovery, next);
    const Tick held = next + msUntilUtcMidnight(next);
    CHECK(health.until == held);
    applyOutcome(health, answered(502), recovery, next + 1);
    CHECK(health.circuit == "cooldown" && health.cause == "rate_limit" && health.until == held);
}

// Standby successors holding a proxy count toward demand, even while the fleet is paused.
void proxyNeedCountsStandbySuccessors() {
    World w;
    auto &fleet = w.add(1);
    fleet.fleet.recoveryOverrides["onRefusal"] = "replace";
    auto supply = proxies(4);
    bindProxies(w.fleets, supply, defaults());
    w.converge();
    CHECK(proxyNeed(w.fleets) == 1);
    const Tick at = epoch();
    applyOutcome(fleet.members[0].health, answered(429, "quota", 600'000), defaults().recovery, at);
    replaceMembers(w.fleets, supply, {{}, {}, at + 1}, defaults());
    CHECK(fleet.members.size() == 2 && fleet.members[1].standby && !fleet.members[1].proxy.empty());
    CHECK(proxyNeed(w.fleets) == 2);
    fleet.fleet.enabled = false;
    CHECK(proxyNeed(w.fleets) == 2);
}

// Supply scheduling: a Suspect proxy is rechecked when recheckMs is 0 and demand is unmet, and
// new entries from a source are checked at once even while a search backoff is still running.
void supplyScheduling() {
    const auto root = std::filesystem::temp_directory_path() / ("anydrip-supply-sched-" + uid());
    std::filesystem::create_directories(root);
    {
        TransportConfig transport;
        transport.sourceBytes = 1024 * 1024;
        configureTransport(transport);

        {
            LocalHttpFixture probe("HTTP/1.1 204 No Content", "");
            Database db((root / "suspect.db").string());
            ProxyRecord r;
            r.url = "http://127.0.0.1:" + std::to_string(probe.port);
            r.allowed = true;
            r.total = 1;
            r.passed = 1;
            r.failures = 1;
            r.verifiedAt = r.checkedAt = epoch() - 5000;
            db.put("proxy:" + r.url, r.json());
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
            supply.setNeed(1);
            bool usable = false;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (std::chrono::steady_clock::now() < deadline) {
                queue.drain();
                supply.pulse();
                const auto &views = supply.views();
                if (views.size() == 1 && views[0].state == ProxyState::Usable) {
                    usable = true;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            CHECK(usable);
            supply.stop();
        }

        {
            LocalHttpFixture badProbe("HTTP/1.1 500 Internal Server Error", "");
            LocalHttpFixture goodProbe("HTTP/1.1 204 No Content", "");
            LocalHttpFixture list("HTTP/1.1 200 OK", "127.0.0.1:" + std::to_string(goodProbe.port) + "\n", 500);
            Database db((root / "fetch.db").string());
            const auto badUrl = "http://127.0.0.1:" + std::to_string(badProbe.port);
            ProxyRecord bad;
            bad.url = badUrl;
            bad.allowed = true;
            bad.checkedAt = 0;
            db.put("proxy:" + badUrl, bad.json());
            const auto listUrl = "http://127.0.0.1:" + std::to_string(list.port) + "/list";
            db.put("source:local", {{"url", listUrl}, {"protocol", "http"}, {"enabled", true}, {"trusted", true},
                                    {"rev", "r1"}, {"updated", epoch() - 10000}});
            JobQueue queue;
            SupplyHooks hooks{[&](std::function<void()> job) { queue.post(std::move(job)); },
                              [](std::string, std::string, J) {}, [] {}};
            Supply supply(db, root.string(), hooks);
            SupplyConfig config;
            config.policy.admission = Admission::TrustedSources;
            config.policy.protocols = {"http"};
            config.policy.freshMs = 60000;
            config.policy.quarantineAfter = 3;
            config.policy.recoveryWins = 1;
            config.probeUrl = "http://127.0.0.1:1/probe";
            config.checkConcurrency = 1;
            config.checkBatch = 10;
            config.probeTimeoutMs = 2000;
            config.recheckMs = 0;
            config.backoffMs = 2000;
            config.backoffMaxMs = 60000;
            config.reserve = 0;
            config.maxEntries = 100;
            config.sourceBytes = 1024 * 1024;
            config.fetchConcurrency = 1;
            config.fetchTimeoutMs = 2000;
            config.sourceRefreshMs = 0;
            supply.configure(config);
            supply.setNeed(1);
            const auto goodUrl = "http://127.0.0.1:" + std::to_string(goodProbe.port);
            bool badFailed = false, goodUsable = false;
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
            while (std::chrono::steady_clock::now() < deadline && !badFailed) {
                queue.drain();
                supply.pulse();
                for (const auto &view : supply.views())
                    if (view.url == badUrl && view.state == ProxyState::Failed)
                        badFailed = true;
                if (!badFailed)
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            CHECK(badFailed);
            deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
            while (std::chrono::steady_clock::now() < deadline && !goodUsable) {
                queue.drain();
                supply.pulse();
                for (const auto &view : supply.views())
                    if (view.url == goodUrl && view.state == ProxyState::Usable)
                        goodUsable = true;
                if (!goodUsable)
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            CHECK(goodUsable);
            supply.stop();
        }
    }
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

// A rate-limited proxy is a probe failure even though no probe failed: its exit IP was refused.
void supplyRateLimitedView() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-supply-rl-" + uid());
    {
        Database db(dir.string());
        ProxyRecord r;
        r.url = "http://10.0.0.9:80";
        r.allowed = true;
        r.total = 1;
        r.passed = 1;
        r.verifiedAt = 0;
        r.checkedAt = epoch();
        r.cooldownUntil = epoch() + 60000;
        r.error = "rate_limited";
        db.put("proxy:" + r.url, r.json());
        SupplyHooks hooks{[](std::function<void()>) {}, [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, dir.string(), hooks);
        SupplyConfig config;
        config.policy.admission = Admission::AnyPassing;
        config.policy.protocols = {"http"};
        config.policy.freshMs = 60000;
        supply.configure(config);
        const auto &views = supply.views();
        CHECK(views.size() == 1);
        CHECK(views[0].state == ProxyState::Cooling);
        CHECK(views[0].failing && views[0].probeFailed);
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

SupplyConfig providerSupplyConfig() {
    SupplyConfig config;
    config.policy.admission = Admission::AnyPassing;
    config.policy.protocols = {"http"};
    config.policy.freshMs = 60000;
    config.policy.quarantineAfter = 3;
    config.policy.recoveryWins = 1;
    config.checkProvider = true;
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
    return config;
}

ProviderProbe opencodeProviderProbe(const std::string &url, Tick rateLimitWaitMs) {
    ProviderProbe probe;
    probe.url = url;
    probe.body = "{}";
    probe.headers = opencodeHeaders("", "opencode/latest/2.0.26/cli");
    probe.rateLimitWaitMs = rateLimitWaitMs;
    probe.freshSession = true;
    return probe;
}

// A 429 on a fresh session is retried once with a new session id; a 200 on the retry admits the
// proxy instead of cooling it.
void providerCheckRotatesSessionOn429() {
    const auto root = std::filesystem::temp_directory_path() / ("anydrip-provider-retry-" + uid());
    std::filesystem::create_directories(root);
    {
        TransportConfig transport;
        transport.sourceBytes = 1024 * 1024;
        configureTransport(transport);
        ScriptedHttpFixture proxy({
            {"HTTP/1.1 429 Too Many Requests", "", {{"Retry-After", "5"}}},
            {"HTTP/1.1 200 OK", "{}", {}},
        });
        Database db((root / "state.db").string());
        ProxyRecord record;
        record.url = "http://127.0.0.1:" + std::to_string(proxy.port);
        record.allowed = true;
        record.addedAt = epoch();
        record.due = true;
        db.put("proxy:" + record.url, record.json());
        JobQueue queue;
        SupplyHooks hooks{[&](std::function<void()> job) { queue.post(std::move(job)); },
                          [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, root.string(), hooks);
        supply.configure(providerSupplyConfig());
        supply.setProviderProbe(opencodeProviderProbe("http://provider.test/chat/completions", 60000));
        supply.setNeed(1);
        CHECK(waitSupply(supply, queue, [&] {
            const auto &views = supply.views();
            return views.size() == 1 && views[0].state == ProxyState::Usable;
        }));
        const auto requests = proxy.seen();
        CHECK(requests.size() == 2);
        auto first = requestHeaders(requests[0]);
        auto second = requestHeaders(requests[1]);
        const auto session = first["x-opencode-session"];
        CHECK(session.starts_with("ses_") && first["x-opencode-session-id"] == session &&
              first["x-session-affinity"] == session && first["x-session-id"] == session);
        CHECK(second["x-opencode-session"].starts_with("ses_") && second["x-opencode-session"] != session);
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

// Without session rotation a 429 is not retried: the same session would be refused again.
void providerCheckWithoutFreshSessionDoesNotRetry() {
    const auto root = std::filesystem::temp_directory_path() / ("anydrip-provider-noretry-" + uid());
    std::filesystem::create_directories(root);
    {
        TransportConfig transport;
        transport.sourceBytes = 1024 * 1024;
        configureTransport(transport);
        ScriptedHttpFixture proxy({
            {"HTTP/1.1 429 Too Many Requests", "", {{"Retry-After", "1"}}},
            {"HTTP/1.1 200 OK", "{}", {}},
        });
        Database db((root / "state.db").string());
        ProxyRecord record;
        record.url = "http://127.0.0.1:" + std::to_string(proxy.port);
        record.allowed = true;
        record.addedAt = epoch();
        record.due = true;
        db.put("proxy:" + record.url, record.json());
        JobQueue queue;
        SupplyHooks hooks{[&](std::function<void()> job) { queue.post(std::move(job)); },
                          [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, root.string(), hooks);
        supply.configure(providerSupplyConfig());
        ProviderProbe probe;
        probe.url = "http://provider.test/chat/completions";
        probe.body = "{}";
        probe.rateLimitWaitMs = 100;
        supply.setProviderProbe(probe);
        supply.setNeed(1);
        CHECK(waitSupply(supply, queue, [&] {
            const auto &views = supply.views();
            return views.size() == 1 && views[0].state == ProxyState::Cooling;
        }));
        CHECK(proxy.seen().size() == 1);
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

// A refusal is read from the body, not only the status: "only from within OpenCode" is about our
// request shape (no verdict on the exit), while the abuse message is the network-level block that
// removes the exit for the long quarantine.
void providerRefusalsAreClassifiedByBody() {
    const auto root = std::filesystem::temp_directory_path() / ("anydrip-provider-body-" + uid());
    std::filesystem::create_directories(root);
    {
        TransportConfig transport;
        transport.sourceBytes = 1024 * 1024;
        configureTransport(transport);
        ScriptedHttpFixture proxy({
            {"HTTP/1.1 403 Forbidden",
             "OpenCode's free tier can only be used from within OpenCode. Download it at https://opencode.ai", {}},
            {"HTTP/1.1 403 Forbidden",
             "OpenCode's free models aren't available from your current network because we've detected abusive "
             "traffic from this IP address.", {}},
        });
        Database db((root / "state.db").string());
        ProxyRecord record;
        record.url = "http://127.0.0.1:" + std::to_string(proxy.port);
        record.allowed = true;
        record.total = 1;
        record.passed = 1;
        record.verifiedAt = record.checkedAt = epoch();
        record.addedAt = epoch();
        db.put("proxy:" + record.url, record.json());
        JobQueue queue;
        SupplyHooks hooks{[&](std::function<void()> job) { queue.post(std::move(job)); },
                          [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, root.string(), hooks);
        auto config = providerSupplyConfig();
        config.policy.blockCooldownMs = 7 * 86'400'000;
        supply.configure(config);
        supply.setProviderProbe(opencodeProviderProbe("http://provider.test/chat/completions", 100));
        supply.setNeed(1);
        supply.recheck(record.url);
        CHECK(waitSupply(supply, queue, [&] { return proxy.seen().size() >= 1; }));
        queue.drain();
        supply.pulse();
        CHECK(supply.views().size() == 1 && supply.views()[0].state == ProxyState::Usable);
        supply.recheck(record.url);
        CHECK(waitSupply(supply, queue, [&] { return proxy.seen().size() >= 2; }));
        queue.drain();
        supply.pulse();
        CHECK(supply.views().size() == 1 && supply.views()[0].state == ProxyState::Cooling);
        const auto rows = supply.list({{"filter", {{"state", "cooling"}}}});
        CHECK(rows["total"] == 1 && rows["rows"][0]["error"] == "network_blocked");
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

// A persistent 429 is the daily free quota: the proxy cools until the next UTC reset (Retry-After
// is jittered and must not shorten that) and is not rechecked early.
void providerCheckCoolingLifecycle() {
    const auto root = std::filesystem::temp_directory_path() / ("anydrip-provider-cool-" + uid());
    std::filesystem::create_directories(root);
    {
        TransportConfig transport;
        transport.sourceBytes = 1024 * 1024;
        configureTransport(transport);
        ScriptedHttpFixture proxy({
            {"HTTP/1.1 429 Too Many Requests", "", {{"Retry-After", "2"}}},
            {"HTTP/1.1 429 Too Many Requests", "", {{"Retry-After", "2"}}},
            {"HTTP/1.1 200 OK", "{}", {}},
        });
        Database db((root / "state.db").string());
        ProxyRecord record;
        record.url = "http://127.0.0.1:" + std::to_string(proxy.port);
        record.allowed = true;
        record.total = 1;
        record.passed = 1;
        record.verifiedAt = record.checkedAt = epoch() - 1000;
        record.addedAt = epoch() - 1000;
        record.due = true;
        db.put("proxy:" + record.url, record.json());
        JobQueue queue;
        SupplyHooks hooks{[&](std::function<void()> job) { queue.post(std::move(job)); },
                          [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, root.string(), hooks);
        auto config = providerSupplyConfig();
        config.recheckMs = 60000; // a rate-limited proxy must not wait for the normal recheck timer
        supply.configure(config);
        supply.setProviderProbe(opencodeProviderProbe("http://provider.test/chat/completions", 100));
        supply.setNeed(1);
        const Tick before = epoch();
        CHECK(waitSupply(supply, queue, [&] {
            const auto &views = supply.views();
            return views.size() == 1 && views[0].state == ProxyState::Cooling;
        }));
        const auto rows = supply.list({{"filter", {{"state", "cooling"}}}});
        CHECK(rows["total"] == 1);
        const Tick cooldownUntil = rows["rows"][0]["cooldownUntil"].get<Tick>();
        CHECK(cooldownUntil >= before + msUntilUtcMidnight(before)); // past Retry-After: to the reset
        CHECK(proxy.seen().size() == 2);
        supply.setNeed(0); // even with demand met, a cooling proxy is rechecked when its wait ends
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        queue.drain();
        supply.pulse();
        CHECK(proxy.seen().size() == 2); // not rechecked while cooling
        const auto requests = proxy.seen();
        const auto first = requestHeaders(requests[0])["x-opencode-session"];
        const auto second = requestHeaders(requests[1])["x-opencode-session"];
        CHECK(first.starts_with("ses_") && second.starts_with("ses_") && first != second);
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

// A proxy cooled by live traffic is rechecked when its cooldown ends and becomes usable again.
void cooledProxyRechecksAndRecovers() {
    const auto root = std::filesystem::temp_directory_path() / ("anydrip-cool-recover-" + uid());
    std::filesystem::create_directories(root);
    {
        TransportConfig transport;
        transport.sourceBytes = 1024 * 1024;
        configureTransport(transport);
        ScriptedHttpFixture proxy({{"HTTP/1.1 204 No Content", "", {}}});
        Database db((root / "state.db").string());
        const auto url = "http://127.0.0.1:" + std::to_string(proxy.port);
        ProxyRecord record;
        record.url = url;
        record.allowed = true;
        record.total = 1;
        record.passed = 1;
        record.verifiedAt = record.checkedAt = epoch();
        record.addedAt = epoch();
        db.put("proxy:" + url, record.json());
        JobQueue queue;
        SupplyHooks hooks{[&](std::function<void()> job) { queue.post(std::move(job)); },
                          [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, root.string(), hooks);
        SupplyConfig config;
        config.policy.admission = Admission::AnyPassing;
        config.policy.protocols = {"http"};
        config.policy.freshMs = 60000;
        config.probeUrl = url + "/probe";
        config.checkConcurrency = 1;
        config.checkBatch = 10;
        config.probeTimeoutMs = 2000;
        config.recheckMs = 60000;
        config.backoffMs = 100;
        config.backoffMaxMs = 1000;
        config.reserve = 0;
        config.maxEntries = 100;
        config.sourceBytes = 1024 * 1024;
        config.fetchConcurrency = 1;
        config.fetchTimeoutMs = 1000;
        config.sourceRefreshMs = 0;
        supply.configure(config);
        supply.setNeed(1);
        supply.trafficFailure(url, 1, 1000);
        CHECK(supply.views().size() == 1 && supply.views()[0].state == ProxyState::Cooling);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        queue.drain();
        supply.pulse();
        CHECK(proxy.seen().empty()); // not rechecked while cooling
        CHECK(waitSupply(supply, queue, [&] {
            const auto &views = supply.views();
            return views.size() == 1 && views[0].state == ProxyState::Usable;
        }, 4000));
        CHECK(proxy.seen().size() == 1);
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

// A trusted loopback source may list loopback proxies; a changing list adds new listeners and
// removed listeners leave the usable set once they stop answering.
void trustedLoopbackSourceChanges() {
    const auto root = std::filesystem::temp_directory_path() / ("anydrip-loopback-source-" + uid());
    std::filesystem::create_directories(root);
    {
        TransportConfig transport;
        transport.sourceBytes = 1024 * 1024;
        configureTransport(transport);
        auto probe = std::make_unique<LocalHttpFixture>("HTTP/1.1 204 No Content", "");
        auto first = std::make_unique<LocalHttpFixture>("HTTP/1.1 204 No Content", "");
        auto second = std::make_unique<LocalHttpFixture>("HTTP/1.1 204 No Content", "");
        auto third = std::make_unique<LocalHttpFixture>("HTTP/1.1 204 No Content", "");
        ScriptedHttpFixture list({
            {"HTTP/1.1 200 OK", "127.0.0.1:" + std::to_string(first->port) + "\n", {}},
        });
        ScriptedHttpFixture untrustedList({
            {"HTTP/1.1 200 OK", "127.0.0.1:" + std::to_string(third->port) + "\n", {}},
        });
        Database db((root / "state.db").string());
        db.put("source:volunteers", {{"url", "http://127.0.0.1:" + std::to_string(list.port) + "/volunteers.txt"},
                                     {"protocol", "http"}, {"enabled", true}, {"trusted", true},
                                     {"rev", "r1"}, {"updated", epoch() - 10000}});
        db.put("source:untrusted", {{"url", "http://127.0.0.1:" + std::to_string(untrustedList.port) + "/list.txt"},
                                    {"protocol", "http"}, {"enabled", true}, {"trusted", false},
                                    {"rev", "r1"}, {"updated", epoch() - 10000}});
        JobQueue queue;
        SupplyHooks hooks{[&](std::function<void()> job) { queue.post(std::move(job)); },
                          [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, root.string(), hooks);
        SupplyConfig config;
        config.policy.admission = Admission::TrustedSources;
        config.policy.protocols = {"http"};
        config.policy.freshMs = 60000;
        config.policy.quarantineAfter = 3;
        config.policy.recoveryWins = 1;
        config.probeUrl = "http://127.0.0.1:" + std::to_string(probe->port) + "/probe";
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
        config.fetchTimeoutMs = 2000;
        config.sourceRefreshMs = 0;
        supply.configure(config);
        supply.setNeed(2);
        const auto firstUrl = "http://127.0.0.1:" + std::to_string(first->port);
        const auto secondUrl = "http://127.0.0.1:" + std::to_string(second->port);
        const auto thirdUrl = "http://127.0.0.1:" + std::to_string(third->port);
        auto stateOf = [&](const std::string &url) {
            for (const auto &view : supply.views())
                if (view.url == url)
                    return view.state;
            return ProxyState::Unchecked;
        };
        auto hasView = [&](const std::string &url) {
            for (const auto &view : supply.views())
                if (view.url == url)
                    return true;
            return false;
        };
        auto sourceRow = [&](const std::string &name) {
            for (const auto &row : supply.sources())
                if (row["name"] == name)
                    return row;
            return J::object();
        };
        CHECK(waitSupply(supply, queue, [&] { return stateOf(firstUrl) == ProxyState::Usable; }));
        CHECK(sourceRow("volunteers")["yield"]["listed"] == 1 && sourceRow("volunteers")["yield"]["held"] == 1 &&
              sourceRow("volunteers")["yield"]["usable"] == 1);
        CHECK(waitSupply(supply, queue, [&] {
            const auto row = sourceRow("untrusted");
            return row.is_object() && row.contains("fetchedAt") && row["fetchedAt"].get<Tick>() > 0;
        }));
        CHECK(!hasView(thirdUrl)); // an untrusted loopback source cannot list loopback proxies
        // The list changes: the old listener is gone and a new one appears. The removed listener
        // is rechecked at once and leaves the usable set; the new one is admitted and checked.
        first.reset();
        list.setReplies({{"HTTP/1.1 200 OK", "127.0.0.1:" + std::to_string(second->port) + "\n", {}}});
        supply.fetchSources("volunteers");
        CHECK(waitSupply(supply, queue, [&] {
            return stateOf(secondUrl) == ProxyState::Usable && stateOf(firstUrl) == ProxyState::Suspect;
        }));
        CHECK(sourceRow("volunteers")["yield"]["listed"] == 1);
        CHECK(stateOf(secondUrl) == ProxyState::Usable);
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

// The reconciler rebuilds the provider probe only when the selected fleet's probe fields change.
void reconcilerProviderProbeFollowsFleetChanges() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-probe-cache-" + uid());
    std::filesystem::create_directories(dir);
    {
        TransportConfig transport;
        transport.sourceBytes = 1024 * 1024;
        configureTransport(transport);
        ScriptedHttpFixture proxy({{"HTTP/1.1 200 OK", "{}", {}}});
        Database db((dir / "state.db").string());
        const auto proxyUrl = "http://127.0.0.1:" + std::to_string(proxy.port);
        ProxyRecord record;
        record.url = proxyUrl;
        record.allowed = true;
        record.addedAt = epoch();
        record.due = true;
        db.put("proxy:" + proxyUrl, record.json());
        JobQueue queue;
        SupplyHooks supplyHooks{[&](std::function<void()> job) { queue.post(std::move(job)); },
                                [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, dir.string(), supplyHooks);
        supply.configure(providerSupplyConfig());
        ReconcilerHooks hooks{[&](std::function<void()> job) { queue.post(std::move(job)); },
                              [](std::string, std::string, J) {},
                              [](std::string, std::string, std::string, std::string, std::string) {},
                              [](std::function<void(bool)> done) { done(true); }};
        Reconciler reconciler(db, supply, "http://127.0.0.1:1/bridge", hooks);
        ReconcilerConfig config;
        config.defaults = defaults();
        config.routerUrl = "http://127.0.0.1:1";
        config.intervalMs = 60000;
        config.backoffMs = 1000;
        config.backoffMaxMs = 10000;
        config.verifyMs = 0;
        config.applyTimeoutMs = 1000;
        config.routerTimeoutMs = 1000;
        config.latencySamples = 10;
        reconciler.configure(config);
        const J body = {{"id", "f1"},
                        {"name", "Lab"},
                        {"count", 1},
                        {"upstream", {{"baseUrl", "http://127.0.0.1:9/v1"}, {"keyEnv", ""},
                                      {"models", J::array({"m1"})}}},
                        {"proxy", {{"mode", "exclusive"}}}};
        FleetState state;
        state.fleet = parseFleet(body, defaults());
        state.credential = newRelayCredential();
        syncMembers(state);
        reconciler.adopt(state);
        reconciler.refresh();
        CHECK(waitSupply(supply, queue, [&] {
            const auto &views = supply.views();
            return views.size() == 1 && views[0].state == ProxyState::Usable;
        }));
        auto first = proxy.seen();
        CHECK(first.size() == 1);
        CHECK(requestBody(first[0]).find("\"model\":\"m1\"") != std::string::npos);
        // Repeated local passes reuse the cached probe; the fixture sees no extra check.
        reconciler.refresh();
        reconciler.refresh();
        queue.drain();
        supply.pulse();
        CHECK(proxy.seen().size() == 1);
        // Changing the fleet's model rebuilds the probe.
        reconciler.save({{"id", "f1"}, {"upstream", {{"models", J::array({"m2"})}}}});
        supply.recheck(proxyUrl);
        CHECK(waitSupply(supply, queue, [&] { return proxy.seen().size() >= 2; }));
        queue.drain();
        const auto second = proxy.seen();
        CHECK(second.size() == 2);
        CHECK(requestBody(second[1]).find("\"model\":\"m2\"") != std::string::npos);
        reconciler.stop();
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// Saving a changed destination or retrying a fleet must clear stale proof and avoidance state.
void retryAndSaveResetMemberProof() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-commands-" + uid());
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
        FleetState state;
        state.fleet = parseFleet(fleetBody(1), defaults());
        state.credential = newRelayCredential();
        state.members.push_back(newMember(1));
        state.members[0].verified = true;
        state.members[0].avoid = "http://10.0.0.1:80";
        reconciler.adopt(state);
        reconciler.save({{"id", "f1"}, {"identity", {{"userAgent", "TestAgent/1.0"}}}});
        CHECK(!reconciler.fleet("f1")->members[0].verified);
        reconciler.adopt(state);
        reconciler.save({{"id", "f1"}, {"proxy", {{"mode", "sticky"}}}});
        CHECK(!reconciler.fleet("f1")->members[0].verified);
        reconciler.adopt(state);
        reconciler.retry("f1");
        CHECK(reconciler.fleet("f1")->members[0].avoid.empty());
        CHECK(!reconciler.fleet("f1")->members[0].verified);
        reconciler.stop();
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// A proxy failure reported for a member that is already gone still cools that proxy.
void removedMemberFailureStillCoolsProxy() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-routefail-" + uid());
    std::filesystem::create_directories(dir);
    {
        Database db((dir / "state.db").string());
        ProxyRecord r;
        r.url = "http://10.0.0.1:80";
        r.allowed = true;
        r.total = 1;
        r.passed = 1;
        r.ms = 5;
        r.avgMs = 5;
        r.verifiedAt = r.checkedAt = epoch();
        db.put("proxy:" + r.url, r.json());
        SupplyHooks supplyHooks{[](std::function<void()>) {}, [](std::string, std::string, J) {}, [] {}};
        Supply supply(db, dir.string(), supplyHooks);
        SupplyConfig supplyConfig;
        supplyConfig.policy.admission = Admission::AnyPassing;
        supplyConfig.policy.protocols = {"http"};
        supplyConfig.policy.freshMs = 60000;
        supplyConfig.checkConcurrency = 1;
        supplyConfig.fetchConcurrency = 1;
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
        CHECK(supply.views().size() == 1 && supply.views()[0].state == ProxyState::Usable);
        reconciler.routeFailed("gone", r.url);
        CHECK(supply.views()[0].state == ProxyState::Usable);
        reconciler.routeFailed("gone", r.url);
        CHECK(supply.views()[0].state == ProxyState::Cooling);
        reconciler.stop();
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// A stale verify schedule must not force a 9Router observe on every pulse.
void staleVerifyScheduleDoesNotSpin() {
    const auto dir = std::filesystem::temp_directory_path() / ("anydrip-reconcile-" + uid());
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
        SupplyConfig supplyConfig;
        supplyConfig.policy.admission = Admission::AnyPassing;
        supplyConfig.policy.protocols = {"http"};
        supplyConfig.policy.freshMs = 60000;
        supplyConfig.checkConcurrency = 1;
        supplyConfig.fetchConcurrency = 1;
        supplyConfig.maxEntries = 100;
        supplyConfig.sourceBytes = 1024 * 1024;
        supply.configure(supplyConfig);
        std::atomic<int> probes{0};
        ReconcilerHooks hooks{[&](std::function<void()> job) { queue.post(std::move(job)); },
                              [](std::string, std::string, J) {},
                              [&](std::string, std::string, std::string, std::string, std::string) { ++probes; },
                              [](std::function<void(bool)> done) { done(true); }};
        Reconciler reconciler(db, supply, bridgeBase, hooks);
        ReconcilerConfig config;
        config.defaults = defaults();
        config.routerUrl = "http://127.0.0.1:" + std::to_string(router.port);
        config.intervalMs = 60000;
        config.backoffMs = 1000;
        config.backoffMaxMs = 10000;
        config.verifyMs = 0;
        config.applyTimeoutMs = 1000;
        config.routerTimeoutMs = 1000;
        config.latencySamples = 10;
        reconciler.configure(config);
        FleetState state;
        state.fleet = parseFleet(fleetBody(1, "direct"), defaults());
        state.fleet.recoveryOverrides["providerPauseSec"] = 1;
        state.credential = newRelayCredential();
        state.members.push_back(newMember(1));
        const auto memberId = state.members[0].id;
        reconciler.adopt(state);
        reconciler.pulse();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (std::chrono::steady_clock::now() < deadline && probes.load() == 0) {
            queue.drain();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(probes.load() == 1);
        // The probe succeeds: the member is verified, so it is no longer a verify target while
        // its scheduled re-check stays in the map.
        reconciler.outcome(memberId, answered(200));
        const auto settle = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
        while (std::chrono::steady_clock::now() < settle) {
            queue.drain();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1100));
        const int before = router.requests.load();
        for (int i = 0; i < 10; ++i) {
            reconciler.pulse();
            queue.drain();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        const int observed = router.requests.load() - before;
        CHECK(observed <= 4);
        CHECK(probes.load() == 1);
        reconciler.stop();
        supply.stop();
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}
} // namespace
