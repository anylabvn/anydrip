// The 9Router round trip of the reconciler: observe, plan, write, and take in the results.
// Network calls run on the single remote worker; everything else on the control thread.
#include "anydrip/control/reconciler.hpp"

namespace anydrip {
namespace {
// Longest dependency chain written in one go: node, connection, combo, then activation.
constexpr int maxChainedPasses = 5;
}

struct Reconciler::Job {
    struct Result {
        std::size_t action;
        std::string id, error;
        int status = -1;
    };
    std::vector<RouterAction> actions;
    std::map<std::string, std::string> credentials; // member -> key, held only while writing
    std::vector<Result> results;
    bool cut = false;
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
    PlanInput input{fleets, *seen, bridgeBase, {}, routable, {}, {}};
    auto job = std::make_shared<Job>();
    for (const auto &[_, state] : fleets)
        for (const auto &member : state.members) {
            const auto key = env(memberKeyEnv(state.fleet, member.index).c_str());
            if (key.empty())
                continue;
            input.keyPresent.insert(member.id);
            job->credentials[member.id] = key;
            const auto written = appliedKeys.find(member.id);
            if (written == appliedKeys.end() || written->second != std::hash<std::string>{}(key))
                input.staleKey.insert(member.id);
        }
    input.suspended = suspendedMembers();
    RemotePlan plan = planRemote(input, ledgers);
    persistLedgers(); // ownership is recorded before anything is written
    for (auto &[_, state] : fleets) {
        bool changed = false;
        for (auto &member : state.members)
            if (const auto ids = plan.observed.find(member.id); ids != plan.observed.end() &&
                (member.nodeId != ids->second.first || member.connectionId != ids->second.second)) {
                member.nodeId = ids->second.first;
                member.connectionId = ids->second.second;
                changed = true;
            }
        const auto recorded = state.replacements.size();
        if (promote(state, plan.ready, epoch())) {
            changed = localDue = remoteDue = true;
            for (auto i = recorded; i < state.replacements.size(); ++i) {
                J meta = state.replacements[i];
                meta["fleet"] = state.fleet.id;
                meta["provider"] = meta["newId"];
                meta["level"] = "warn";
                hooks.log("fleet", "member_replaced", meta);
            }
        }
        if (changed)
            persist(state);
    }
    const bool promoted = remoteDue;
    verifyMembers(plan.ready);
    provisioned = plan.provisioned;
    foreign = plan.foreign;
    finishRemovals(plan);
    if (plan.actions.empty()) {
        busy = false;
        backoff = 0;
        chained = 0;
        routerError.clear();
        nextRemote = promoted ? 0 : now() + config.intervalMs;
        verify();
        return;
    }
    job->actions = std::move(plan.actions);
    asio::post(*remote, [this, job, router = RouterClient{config.routerUrl, config.routerTimeoutMs}, flag = alive,
                         post = hooks.post, limit = config.applyTimeoutMs] {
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
        J meta = {{"provider", action.combo() ? "" : action.owner},
                  {"combo", action.combo() ? action.owner : ""},
                  {"level", result.error.empty() ? "info" : "error"}};
        if (!result.error.empty()) {
            failed = true;
            routerError = result.error;
            if (result.status == 0 || result.status == 401 || result.status == 403)
                routerStatus = result.status;
            meta["error"] = result.error;
        }
        hooks.log("router", actionName(action.kind), meta);
        FleetState *state = nullptr;
        auto *member = action.combo() ? nullptr : memberById(action.owner, &state);
        if (!member)
            continue;
        if (!result.error.empty()) {
            // An unreachable or locked 9Router says nothing about this member's resources.
            if (result.status != 0 && result.status != 401 && result.status != 403 && result.status != 429) {
                ++writeErrors[member->id];
                localDue = true;
            }
            continue;
        }
        writeErrors.erase(member->id);
        using Kind = RouterAction::Kind;
        if (action.kind == Kind::CreateNode)
            member->nodeId = result.id;
        if (action.kind == Kind::CreateConnection)
            member->connectionId = result.id;
        if (action.kind == Kind::CreateConnection || action.kind == Kind::UpdateConnection)
            if (const auto key = job->credentials.find(member->id); key != job->credentials.end())
                appliedKeys[member->id] = std::hash<std::string>{}(key->second);
        persist(*state);
    }
    if (failed)
        backOff();
    else if (job->cut || ++chained < maxChainedPasses) {
        backoff = nextRemote = 0;
        remoteDue = true;
    } else { // still not converged: do not spin on a 9Router that ignores writes
        chained = 0;
        backOff();
    }
}

void Reconciler::finishRemovals(const RemotePlan &plan) {
    for (const auto &name : plan.releasedCombos)
        ledgers.erase(name);
    if (!plan.releasedCombos.empty())
        persistLedgers();
    for (auto it = fleets.begin(); it != fleets.end();) {
        auto &state = it->second;
        const auto before = state.members.size();
        std::erase_if(state.members, [&](const Member &m) { return m.retiring && plan.removed.contains(m.id); });
        for (const auto &id : plan.removed) {
            latencies.erase(id);
            appliedKeys.erase(id);
            writeErrors.erase(id);
            verifyAfter.erase(id);
        }
        // The fleet record goes last, after its resources and combo entries are gone.
        const bool comboPending = ledgers.contains(state.fleet.combo) &&
                                  std::none_of(fleets.begin(), fleets.end(), [&](const auto &other) {
                                      return !other.second.removing &&
                                             other.second.fleet.combo == state.fleet.combo;
                                  });
        if (state.removing && state.members.empty() && !comboPending) {
            db.erase("fleet:" + it->first);
            hooks.log("fleet", "removed", {{"fleet", it->first}, {"level", "info"}});
            it = fleets.erase(it);
            continue;
        }
        if (state.members.size() != before)
            persist(state);
        ++it;
    }
}

// Every new member is called once through its own path before it counts: bridge, its proxy
// and its identity, on the model list, which spends no quota.
void Reconciler::verifyMembers(const std::set<std::string> &ready) {
    for (const auto &[_, state] : fleets)
        for (const auto &member : state.members) {
            if (member.verified || member.retiring || !state.fleet.enabled || !ready.contains(member.id) ||
                member.health.circuit != "closed") {
                verifyAfter.erase(member.id); // nothing to retry
                continue;
            }
            if (verifyAfter[member.id] > now())
                continue;
            const auto key = env(memberKeyEnv(state.fleet, member.index).c_str());
            if (key.empty())
                continue;
            verifyAfter[member.id] = now() + state.fleet.recovery(config.defaults).providerPauseSec * Tick(1000);
            if (hooks.probe)
                hooks.probe(member.id, state.fleet.kind == "anthropic-compatible" ? "x-api-key: " + key
                                                                                  : "Authorization: Bearer " + key);
        }
}

// Optional end-to-end test through 9Router, off by default because it can consume quota.
void Reconciler::verify() {
    if (!config.verifyMs || now() < nextVerify)
        return;
    nextVerify = now() + config.verifyMs;
    std::vector<std::pair<std::string, std::string>> targets;
    for (const auto &[_, state] : fleets)
        for (const auto &member : state.members)
            if (state.fleet.enabled && provisioned.contains(member.id))
                targets.push_back({member.id, member.connectionId});
    asio::post(*remote, [this, targets, router = RouterClient{config.routerUrl, config.routerTimeoutMs},
                         flag = alive, post = hooks.post] {
        for (const auto &[member, connection] : targets) {
            if (!*flag)
                return;
            bool valid = false;
            try {
                valid = router.call("POST", "providers/" + connection + "/test").value("valid", false);
            } catch (const std::exception &) {
            }
            post([this, member = member, valid, flag] {
                if (*flag)
                    hooks.log("fleet", "member_verified",
                              {{"provider", member}, {"ok", valid}, {"level", valid ? "info" : "warn"}});
            });
        }
    });
}
} // namespace anydrip
