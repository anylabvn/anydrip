#include "anydrip/control/fleet/binding.hpp"

namespace anydrip {
namespace {
constexpr Tick hourMs = 3'600'000;           // window of fleet.maxReplacementsPerHour
constexpr std::size_t keptReplacements = 100; // the largest allowance the schema permits
constexpr int okFloor = 100, serverError = 500;

bool proxyAlive(const Fleet &fleet, const std::string &url, const std::vector<ProxyView> &proxies) {
    return std::any_of(proxies.begin(), proxies.end(), [&](const ProxyView &view) {
        return view.url == url && retained(view.state) &&
               (fleet.protocols.empty() ||
                std::find(fleet.protocols.begin(), fleet.protocols.end(), view.protocol) != fleet.protocols.end());
    });
}

// Errors count against one member at once when the service demonstrably works for a peer;
// writes rejected by 9Router need a working peer too, unless there is none.
bool worksForAPeer(const FleetState &state, const Member &member, const ReplaceFacts &facts, bool writes) {
    bool alone = true;
    for (const auto &other : state.members) {
        if (other.id == member.id || !other.active())
            continue;
        alone = false;
        if (writes ? facts.provisioned.contains(other.id)
                   : other.health.lastOkAt && other.health.lastOkAt >= member.health.streakSince)
            return true;
    }
    return writes && alone;
}

// Without a peer to compare with, only a fresh probe of the proxy tells the two apart.
std::string blameErrors(const FleetState &state, Member &member, const std::vector<ProxyView> &proxies,
                        const ReplaceFacts &facts) {
    if (worksForAPeer(state, member, facts, false))
        return "errors";
    const auto view = std::find_if(proxies.begin(), proxies.end(),
                                   [&](const ProxyView &v) { return v.url == member.proxy; });
    if (!facts.probeConfigured || state.fleet.direct() || state.fleet.perRequest() || view == proxies.end()) {
        member.upstreamDown = true;
        return "";
    }
    if (view->checkedAt < member.health.streakSince) {
        member.recheck = true;
        return "";
    }
    if (view->failing)
        return "proxy";
    member.upstreamDown = true;
    return "";
}

// The proxy is gone or no longer eligible.
bool lostProxy(const Fleet &fleet, const Member &member, const std::vector<ProxyView> &proxies) {
    return !fleet.direct() && !fleet.perRequest() && member.established() && !member.proxy.empty() &&
           !proxyAlive(fleet, member.proxy, proxies);
}

const ProxyView *viewOf(const std::vector<ProxyView> &proxies, const std::string &url) {
    const auto found = std::find_if(proxies.begin(), proxies.end(), [&](const ProxyView &v) { return v.url == url; });
    return found == proxies.end() ? nullptr : &*found;
}

// Failing because of checks or traffic, as opposed to a decision of the user.
bool brokeByItself(const ProxyView *view) {
    return view && (view->state == ProxyState::Cooling || view->state == ProxyState::Quarantine);
}

// When every member of a group loses its way out at once, the service or the check address
// is the likelier cause. The proxy counts as dead only if its own check failed and a spare
// has passed one since, which shows the check address works.
bool provenDead(const Member &member, const std::vector<ProxyView> &proxies) {
    const auto *view = viewOf(proxies, member.proxy);
    if (!brokeByItself(view))
        return true;
    if (!view->probeFailed || member.health.lastOkAt > view->checkedAt)
        return false;
    return std::any_of(proxies.begin(), proxies.end(), [&](const ProxyView &spare) {
        return bindable(spare.state) && !spare.probeFailed && spare.checkedAt >= view->checkedAt;
    });
}

bool wholeGroupLost(const FleetState &state, const std::vector<ProxyView> &proxies) {
    bool any = false;
    for (const auto &member : state.members) {
        if (!member.active())
            continue;
        if (!lostProxy(state.fleet, member, proxies))
            return false;
        any = true;
    }
    return any;
}

std::string breakage(const FleetState &state, Member &member, const std::vector<ProxyView> &proxies,
                     const ReplaceFacts &facts, const Recovery &recovery, bool groupLost) {
    if (lostProxy(state.fleet, member, proxies)) {
        // A check that failed before the last successful call is outdated.
        const auto *view = viewOf(proxies, member.proxy);
        if (groupLost ? provenDead(member, proxies)
                      : !(brokeByItself(view) && member.health.lastOkAt > view->checkedAt))
            return "proxy";
        member.upstreamDown = groupLost;
        member.recheck = groupLost;
        return "";
    }
    if (member.health.streak >= recovery.replaceAfterFailures)
        if (const auto cause = blameErrors(state, member, proxies, facts); !cause.empty())
            return cause;
    const auto rejected = facts.writeErrors.find(member.id);
    if (rejected != facts.writeErrors.end() && rejected->second >= recovery.replaceAfterFailures &&
        worksForAPeer(state, member, facts, true))
        return "resource";
    return "";
}

// A way out for a successor, or nothing when the supply has to deliver one first.
bool freeProxy(const std::map<std::string, FleetState> &fleets, const Fleet &fleet,
               const std::vector<ProxyView> &proxies, const std::string &avoid, std::string &chosen) {
    chosen.clear();
    if (fleet.direct())
        return true;
    std::set<std::string> exclusive, held;
    for (const auto &[_, other] : fleets)
        for (const auto &member : other.members) {
            held.insert(member.proxy);
            if (other.fleet.exclusive())
                exclusive.insert(member.proxy);
        }
    for (const auto &view : proxies) {
        if (view.url == avoid || !bindable(view.state) || exclusive.contains(view.url) || (fleet.exclusive() && held.contains(view.url)) ||
            !proxyAlive(fleet, view.url, proxies))
            continue;
        if (!fleet.perRequest())
            chosen = view.url;
        return true;
    }
    return false;
}
} // namespace

Proof judgeProof(const OutputOutcome &outcome) {
    const int status = outcome.status;
    if (status == 401 || status == 403 || status == 429 || outcome.error == "auth" || outcome.error == "quota" ||
        outcome.error == "denied")
        return Proof::Refused;
    // "established" means proxy and TLS were up when the request left.
    const bool answered = outcome.established && !outcome.proxyFailure &&
                          (outcome.error.empty() || outcome.error.starts_with("http_"));
    if (!answered || status < okFloor)
        return Proof::Unreachable;
    return status < serverError ? Proof::Proven : Proof::ServiceDown;
}

bool discardSuccessor(FleetState &state, const std::string &memberId, Tick at) {
    for (auto &next : state.members) {
        if (next.id != memberId || !next.standby)
            continue;
        for (auto &old : state.members)
            if (old.id == next.replaces)
                old.avoid = next.proxy;
        next.standby = false;
        next.retiring = true;
        next.proxy.clear();
        state.attempts.push_back(at);
        while (state.attempts.size() > keptReplacements)
            state.attempts.erase(state.attempts.begin());
        return true;
    }
    return false;
}

bool attemptsExhausted(const FleetState &state, const Recovery &recovery, Tick at) {
    const Tick from = std::max(at - hourMs, state.windowFrom);
    return std::count_if(state.attempts.begin(), state.attempts.end(), [&](const J &entry) {
               return entry.get<Tick>() > from;
           }) >= recovery.maxProbeAttemptsPerHour;
}

bool attemptAllowed(const FleetState &state, const Recovery &recovery, const ReplaceFacts &facts) {
    const Tick from = std::max(facts.at - hourMs, state.windowFrom);
    int recent = 0;
    Tick last = 0;
    for (const auto &entry : state.attempts)
        if (entry.get<Tick>() > from) {
            ++recent;
            last = std::max(last, entry.get<Tick>());
        }
    if (!recent)
        return true;
    Tick wait = facts.backoffMs;
    for (int i = 1; i < recent && wait < facts.backoffMaxMs; ++i)
        wait *= 2;
    return !attemptsExhausted(state, recovery, facts.at) && facts.at >= last + std::min(wait, facts.backoffMaxMs);
}

const Member *successorOf(const FleetState &state, const std::string &memberId) {
    for (const auto &member : state.members)
        if (member.replaces == memberId && !member.retiring)
            return &member;
    return nullptr;
}

bool allowanceLeft(const FleetState &state, const Recovery &recovery, Tick at) {
    const Tick from = std::max(at - hourMs, state.windowFrom);
    int used = int(std::count_if(state.members.begin(), state.members.end(),
                                 [](const Member &m) { return m.standby; }));
    for (const auto &entry : state.replacements)
        used += entry.value("at", Tick(0)) > from;
    return used < recovery.maxReplacementsPerHour;
}

bool replaceMembers(std::map<std::string, FleetState> &fleets, const std::vector<ProxyView> &proxies,
                    const ReplaceFacts &facts, const FleetDefaults &defaults) {
    bool changed = false;
    for (auto &[_, state] : fleets) {
        if (state.removing || !state.fleet.enabled)
            continue;
        const auto recovery = state.fleet.recovery(defaults);
        const bool groupLost = wholeGroupLost(state, proxies);
        // A successor joins the list at once, so the hourly limit and the proxy choice of
        // the next one account for it. Appending moves members: address them by position.
        for (std::size_t i = 0, existing = state.members.size(); i < existing; ++i) {
            auto &member = state.members[i];
            member.recheck = member.upstreamDown = false;
            if (!member.active())
                continue;
            if (member.health.frozen()) { // never replaced or moved while refused upstream
                for (auto &other : state.members)
                    if (other.standby && other.replaces == member.id) {
                        other.standby = false;
                        other.retiring = true;
                        other.proxy.clear();
                        changed = true;
                    }
                continue;
            }
            const auto cause = breakage(state, member, proxies, facts, recovery, groupLost);
            if (recovery.onFailure == "rebind-proxy") {
                if (!cause.empty() && cause != "resource" && !member.proxy.empty()) {
                    member.avoid = std::exchange(member.proxy, "");
                    member.health.streak = 0;
                    changed = true;
                }
                continue;
            }
            const auto *successor = successorOf(state, member.id);
            // A proxy that recovered, or a success, undoes the verdict unless the operator
            // has to look (stop) or the successor is already on its way.
            const bool sticky = !member.failure.empty() && (recovery.onFailure == "stop" || successor);
            const auto verdict = sticky ? member.failure : cause;
            if (verdict != member.failure) {
                member.failure = verdict;
                changed = true;
            }
            std::string proxy;
            if (verdict.empty() || successor || recovery.onFailure != "replace" ||
                !allowanceLeft(state, recovery, facts.at) || !attemptAllowed(state, recovery, facts) ||
                !freeProxy(fleets, state.fleet, proxies, member.avoid, proxy))
                continue;
            auto next = newMember(member.index);
            next.name = member.name;
            next.standby = true;
            next.replaces = member.id;
            next.proxy = proxy;
            state.members.push_back(std::move(next)); // `member` is not used after this
            changed = true;
        }
    }
    return changed;
}

bool promote(FleetState &state, const std::set<std::string> &ready, Tick at) {
    bool changed = false;
    for (auto &next : state.members) {
        if (!next.standby || !next.verified || !ready.contains(next.id))
            continue;
        for (auto &old : state.members) {
            if (old.id != next.replaces || !old.active() || old.health.frozen())
                continue;
            next.standby = false;
            old.retiring = true;
            old.proxy.clear();
            state.replacements.push_back(
                {{"at", at}, {"oldId", old.id}, {"newId", next.id}, {"reason", old.failure}});
            while (state.replacements.size() > keptReplacements)
                state.replacements.erase(state.replacements.begin());
            changed = true;
        }
    }
    return changed;
}
} // namespace anydrip
