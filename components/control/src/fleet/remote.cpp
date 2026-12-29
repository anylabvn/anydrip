// The 9Router round trip of the reconciler: observe, plan, write, and take in the results.
// Network calls run on the single remote worker; everything else on the control thread.
#include "anydrip/control/reconciler.hpp"

namespace anydrip {
namespace {
// Longest dependency chain written in one go: node, connection, then activation.
constexpr int maxChainedPasses = 5;
}

struct Reconciler::Job {
    struct Result {
        std::size_t action;
        std::string id, error;
        int status = -1;
    };
    std::vector<RouterAction> actions;
    std::map<std::string, std::string> credentials; // fleet -> relay credential, held only while writing
    std::vector<Result> results;
    bool cut = false;
    std::string error; // set when the batch itself failed before it could run
};

void Reconciler::observeRemote() {
    busy = true;
    remoteDue = false;
    asio::post(*remote, [this, router = RouterClient{config.routerUrl, config.routerTimeoutMs}, flag = alive,
                         post = hooks.post] {
        if (!*flag)
            return;
        int status = -1;
        std::string error;
        auto seen = std::make_shared<RouterSnapshot>();
        try {
            *seen = observe(router);
        } catch (const RouterError &e) {
            status = e.status;
            error = e.what();
        } catch (const std::exception &) {
            status = 0;
            error = "Không đọc được dữ liệu từ 9Router.";
        }
        post([this, status, error, seen, flag] {
            if (*flag)
                finishStep([&] { planned(status, error, seen); });
        });
    });
}

// The remote worker hands its result back here. The job runs on the control thread, so
// whatever it throws is caught there: `busy` must be cleared or nothing is observed again.
void Reconciler::stepFailed(const std::string &error) {
    busy = false;
    backOff();
    hooks.log("fleet", "reconcile_failed", {{"error", error}, {"level", "error"}});
}

void Reconciler::backOff() {
    backoff = backoff ? std::min(backoff * 2, config.backoffMaxMs) : config.backoffMs;
    nextRemote = now() + backoff;
    chained = 0;
}

void Reconciler::planned(int status, const std::string &error, std::shared_ptr<const RouterSnapshot> seen) {
    observed = true;
    if (!error.empty()) {
        if (routerStatus != status)
            hooks.log("router", "observe_failed", {{"status", status}, {"error", error}, {"level", "error"}});
        routerStatus = status;
        routerError = error;
        provisioned.clear();
        busy = false;
        backOff();
        return;
    }
    routerStatus = -1;
    PlanInput input{fleets, *seen, bridgeBase, {}, {}, {}};
    auto job = std::make_shared<Job>();
    for (const auto &[id, state] : fleets) {
        bool key = false, open = false;
        for (const auto &member : state.members) {
            if (!member.active())
                continue;
            key |= state.fleet.noAuth() || !this->key(member.id).empty();
            open |= routable.contains(member.id);
        }
        if (key)
            input.keyPresent.insert(id);
        if (open)
            input.routable.insert(id);
        if (state.credential.empty())
            continue;
        job->credentials[id] = state.credential;
        const auto written = appliedKeys.find(id);
        if (written == appliedKeys.end() || written->second != std::hash<std::string>{}(state.credential))
            input.staleKey.insert(id);
    }
    RemotePlan plan = planRemote(input);
    readyFleets = plan.ready;
    for (auto &[id, state] : fleets) {
        bool changed = false;
        if (const auto ids = plan.observed.find(id); ids != plan.observed.end() &&
            (state.nodeId != ids->second.first || state.connectionId != ids->second.second)) {
            state.nodeId = ids->second.first;
            state.connectionId = ids->second.second;
            changed = true;
        }
        if (const auto pool = plan.proxyPools.find(id); pool != plan.proxyPools.end() &&
            state.proxyPoolId != pool->second) {
            state.proxyPoolId = pool->second;
            changed = true;
        }
        if (promoteReady(state, plan.ready))
            changed = localDue = remoteDue = true;
        if (changed)
            persist(state);
    }
    const bool promoted = remoteDue;
    provisioned = plan.provisioned;
    foreign = plan.foreign;
    finishRemovals(plan);
    verifyMembers(plan.ready);
    if (plan.actions.empty()) {
        busy = false;
        backoff = 0;
        chained = 0;
        routerError.clear();
        nextRemote = promoted ? 0 : now() + config.intervalMs;
        verify();
        if (remoteDue)
            observeRemote();
        return;
    }
    job->actions = std::move(plan.actions);
    applyRemote(job);
}

// Every action is attempted even when one throws: a rejected write on one fleet says nothing
// about the next one. The exception is recorded against its owner and handled like any failure.
void Reconciler::applyRemote(std::shared_ptr<Job> job) {
    asio::post(*remote, [this, job, router = RouterClient{config.routerUrl, config.routerTimeoutMs}, flag = alive,
                         post = hooks.post, limit = config.applyTimeoutMs] {
        try {
            if (!*flag)
                return;
            const Tick deadline = now() + limit;
            std::set<std::string> failed;
            for (std::size_t i = 0; i < job->actions.size() && *flag; ++i) {
                const auto &action = job->actions[i];
                if (now() >= deadline) {
                    job->cut = true;
                    break;
                }
                if (failed.contains(action.owner))
                    continue;
                Job::Result result{i, "", "", -1};
                try {
                    const auto key = job->credentials.find(action.owner);
                    result.id = execute(router, action, key == job->credentials.end() ? "" : key->second);
                } catch (const RouterError &e) {
                    result.error = e.what();
                    result.status = e.status;
                } catch (const std::exception &) {
                    result.error = "9Router trả dữ liệu không tương thích.";
                    result.status = 200;
                }
                failed.insert(result.error.empty() ? std::string() : action.owner);
                job->results.push_back(result);
                // Without a reachable, authenticated 9Router nothing else can succeed.
                if (result.status == 0 || result.status == 401 || result.status == 403)
                    break;
            }
        } catch (const std::exception &error) {
            job->cut = true;
            job->error = error.what();
        }
        post([this, job, flag] {
            if (*flag)
                finishStep([&] { applied(job); });
        });
    });
}

void Reconciler::applied(std::shared_ptr<Job> job) {
    busy = false;
    routerError.clear();
    bool failed = false;
    for (const auto &result : job->results) {
        const auto &action = job->actions[result.action];
        J meta = {{"fleet", action.owner}, {"level", result.error.empty() ? "info" : "error"}};
        if (!result.error.empty()) {
            failed = true;
            routerError = result.error;
            if (result.status == 0 || result.status == 401 || result.status == 403)
                routerStatus = result.status;
            meta["error"] = result.error;
        }
        hooks.log("router", actionName(action.kind), meta);
        const auto found = fleets.find(action.owner);
        if (found == fleets.end())
            continue;
        auto &state = found->second;
        if (!result.error.empty()) {
            // An unreachable or locked 9Router says nothing about this fleet's resources.
            if (result.status != 0 && result.status != 401 && result.status != 403 && result.status != 429) {
                ++writeErrors[action.owner];
                localDue = true;
            }
            continue;
        }
        writeErrors.erase(action.owner);
        using Kind = RouterAction::Kind;
        if (action.kind == Kind::CreateNode)
            state.nodeId = result.id;
        if (action.kind == Kind::CreateConnection)
            state.connectionId = result.id;
        if (action.kind == Kind::CreateProxyPool)
            state.proxyPoolId = result.id;
        if (action.kind == Kind::CreateConnection || action.kind == Kind::UpdateConnection ||
            action.kind == Kind::CreateProxyPool || action.kind == Kind::UpdateProxyPool)
            if (const auto key = job->credentials.find(action.owner); key != job->credentials.end())
                appliedKeys[action.owner] = std::hash<std::string>{}(key->second);
        persist(state);
    }
    if (failed)
        backOff();
    else if (!job->error.empty()) { // the batch itself threw: report it, wait, try again later
        hooks.log("router", "apply_failed", {{"error", job->error}, {"level", "error"}});
        backOff();
    } else if (job->cut || ++chained < maxChainedPasses) {
        backoff = nextRemote = 0;
        remoteDue = true;
        observeRemote();
    } else { // still not converged: do not spin on a 9Router that ignores writes
        chained = 0;
        backOff();
    }
}

// A verified successor takes the old member's place as soon as the fleet's resources are in sync.
bool Reconciler::promoteReady(FleetState &state, const std::set<std::string> &ready) {
    const auto recorded = state.replacements.size();
    if (!promote(state, ready, epoch(), state.fleet.recovery(config.defaults).replacesRefusals()))
        return false;
    for (auto i = recorded; i < state.replacements.size(); ++i) {
        J meta = state.replacements[i];
        meta["fleet"] = state.fleet.id;
        meta["provider"] = meta["newId"];
        meta["level"] = "warn";
        hooks.log("fleet", "member_replaced", meta);
    }
    finishRemovals(RemotePlan{}); // keep the pool at its configured size at once
    return true;
}

void Reconciler::finishRemovals(const RemotePlan &plan) {
    // Members live only in fleet state, so a retired member leaves the list at once.
    for (auto &[id, state] : fleets) {
        const auto before = state.members.size();
        for (const auto &member : state.members)
            if (member.retiring) {
                latencies.erase(member.id);
                memberFailovers.erase(member.id);
                ttfbSamples.erase(member.id);
                verifyAfter.erase(member.id);
                probesInFlight.erase(member.id);
            }
        std::erase_if(state.members, [](const Member &m) { return m.retiring; });
        if (state.members.size() != before)
            persist(state);
    }
    for (const auto &id : plan.removed) {
        const auto it = fleets.find(id);
        if (it == fleets.end())
            continue;
        auto &state = it->second;
        appliedKeys.erase(id);
        writeErrors.erase(id);
        verifyAfter.erase(id);
        // The fleet record goes last, after its provider is gone from 9Router.
        if (state.removing) {
            db.erase("fleet:" + id);
            traffic.erase(id);
            hooks.log("fleet", "removed", {{"fleet", id}, {"level", "info"}});
            readyFleets.erase(id);
            fleets.erase(it);
        }
    }
    rebuildMemberIndex();
}

// The fleet provider is called once through the bridge with the fleet credential; the member the
// bridge is asked to prove serves the probe through its own proxy and counts as verified when it
// answers. A successor waiting to be swapped in is proven first.
void Reconciler::verifyMembers(const std::set<std::string> &ready) {
    for (const auto &[id, state] : fleets) {
        if (state.removing || !state.fleet.enabled || !ready.contains(id) || state.credential.empty() ||
            state.fleet.models.empty())
            continue;
        std::vector<const Member *> targets;
        for (const auto &member : state.members) {
            if (member.retiring || member.health.circuit != "closed" || !member.failure.empty() ||
                (!state.fleet.direct() && routes(member.id).empty()))
                continue;
            if (member.standby || !member.verified)
                targets.push_back(&member);
        }
        std::stable_sort(targets.begin(), targets.end(),
                         [](const Member *a, const Member *b) { return a->standby && !b->standby; });
        for (const auto *target : targets) {
            const Tick at = now();
            if (verifyAfter[target->id] > at)
                continue;
            // A slow probe (opencode retries a 429 once) can outlive providerPauseSec. Keep one
            // probe per member in flight instead of piling up duplicates on the probe workers.
            const Tick limit = Tick(std::max(1, config.probeTimeoutMs)) * 2 + 5000;
            if (const auto pending = probesInFlight.find(target->id);
                pending != probesInFlight.end() && at - pending->second < limit)
                continue;
            verifyAfter[target->id] = at + state.fleet.recovery(config.defaults).providerPauseSec * Tick(1000);
            if (hooks.probe) {
                probesInFlight[target->id] = at;
                hooks.probe(id, target->id,
                            state.fleet.kind == "anthropic-compatible" ? "x-api-key: " + state.credential
                                                                      : "Authorization: Bearer " + state.credential,
                            state.fleet.kind, state.fleet.models.front());
            }
        }
    }
}

// Optional end-to-end test through 9Router, off by default because it can consume quota.
void Reconciler::verify() {
    if (!config.verifyMs || now() < nextVerify)
        return;
    nextVerify = now() + config.verifyMs;
    std::vector<std::pair<std::string, std::string>> targets;
    for (const auto &[id, state] : fleets)
        if (state.fleet.enabled && provisioned.contains(id) && !state.connectionId.empty())
            targets.push_back({id, state.connectionId});
    asio::post(*remote, [this, targets, router = RouterClient{config.routerUrl, config.routerTimeoutMs},
                         flag = alive, post = hooks.post] {
        for (const auto &[fleet, connection] : targets) {
            if (!*flag)
                return;
            bool valid = false;
            try {
                valid = router.call("POST", "providers/" + connection + "/test").value("valid", false);
            } catch (const std::exception &) {
            }
            post([this, fleet = fleet, valid, flag] {
                if (*flag)
                    hooks.log("fleet", "member_verified",
                              {{"fleet", fleet}, {"ok", valid}, {"level", valid ? "info" : "warn"}});
            });
        }
    });
}
} // namespace anydrip
