#include "anydrip/control/reconciler.hpp"
#include "anydrip/core/settings.hpp"

namespace anydrip {
namespace {
constexpr Tick localPeriodMs = 1000; // time-based state (cooldowns, freshness) is re-read this often
}

ReconcilerConfig ReconcilerConfig::from(const Settings &settings, const std::string &routerUrl) {
    constexpr Tick second = 1000;
    ReconcilerConfig c;
    c.defaults = FleetDefaults::from(settings);
    c.routerUrl = routerUrl;
    c.intervalMs = settings.integer("fleet.reconcileSec") * second;
    c.backoffMs = settings.integer("fleet.backoffMs");
    c.backoffMaxMs = settings.integer("fleet.backoffMaxSec") * second;
    c.verifyMs = settings.integer("fleet.verifySec") * second;
    c.applyTimeoutMs = settings.integer("fleet.applyTimeoutSec") * second;
    c.routerTimeoutMs = settings.integer("router.apiTimeoutMs");
    c.latencySamples = settings.integer("system.recentItems");
    return c;
}

Reconciler::Reconciler(Database &store, Supply &proxies, std::string bridge, ReconcilerHooks callbacks)
    : db(store), supply(proxies), bridgeBase(std::move(bridge)), hooks(std::move(callbacks)),
      remote(std::make_unique<asio::thread_pool>(1)) {
    const J storedFleets = db.all("fleet:");
    for (const auto &[id, stored] : storedFleets.items())
        try {
            auto state = FleetState::from(stored);
            if (state.credential.empty()) { // a fleet stored before the fleet-scoped bridge
                state.credential = newRelayCredential();
                db.put("fleet:" + id, state.json());
            }
            fleets.emplace(id, std::move(state));
        } catch (const std::exception &) {
            hooks.log("fleet", "stored_fleet_unreadable", {{"fleet", id}, {"level", "error"}});
        }
}

Reconciler::~Reconciler() { stop(); }

void Reconciler::stop() {
    *alive = false;
    if (remote) {
        remote->stop();
        remote->join();
        remote.reset();
    }
}

void Reconciler::configure(const ReconcilerConfig &next) {
    config = next;
    backoff = nextRemote = 0;
    localDue = remoteDue = true;
}

void Reconciler::trigger() { localDue = true; }
void Reconciler::refresh() { local(); }

void Reconciler::local() {
    localDue = false;
    nextLocal = now() + localPeriodMs;
    bool changed = false;
    std::set<std::string> dirty;
    for (auto &[id, state] : fleets) {
        if (syncMembers(state))
            dirty.insert(id);
        for (auto &member : state.members) {
            const auto before = member.health.circuit;
            expireHealth(member.health, epoch());
            if (before != member.health.circuit)
                dirty.insert(id);
        }
    }
    supply.setNeed(proxyNeed(fleets));
    const auto seen = views = supply.views();
    ReplaceFacts facts{writeErrors, provisioned, epoch(), supply.probeConfigured(), config.backoffMs,
                       config.backoffMaxMs, checkAddress};
    if (replaceMembers(fleets, seen, facts, config.defaults)) {
        changed = true;
        for (const auto &[id, _] : fleets)
            dirty.insert(id);
    }
    // Every member of a fleet is down: ask the check address directly, so the next pass can tell
    // a dead proxy from a dead service instead of replacing a whole group.
    const bool groupDown = checkAddressNeeded(fleets, seen, config.defaults);
    if (groupDown && checkAddress != CheckAddress::Reachable && hooks.checkUrl && !askedCheck) {
        askedCheck = true;
        askCheckAddress();
    }
    if (!groupDown) { // nothing is broken as a group: the next such failure asks the address again
        checkAddress = CheckAddress::Unknown;
        askedCheck = false;
    }
    for (const auto &[_, state] : fleets)
        for (const auto &member : state.members)
            if (member.recheck)
                supply.recheck(member.proxy);
    std::map<std::string, std::string> bound;
    for (const auto &[_, state] : fleets)
        for (const auto &member : state.members)
            bound[member.id] = member.proxy;
    if (bindProxies(fleets, views, config.defaults))
        for (const auto &[id, state] : fleets)
            for (auto &member : fleets.at(id).members)
                if (bound[member.id] != member.proxy) {
                    if (!member.proxy.empty() && !state.fleet.perRequest()) {
                        member.verified = false; // a new way out has to be proven again, at once
                        verifyAfter.erase(member.id);
                    }
                    dirty.insert(id);
                    changed = true;
                    hooks.log("fleet", member.proxy.empty() ? "proxy_released" : "proxy_bound",
                              {{"fleet", id}, {"provider", member.id}, {"level", "info"},
                               {"proxy", member.proxy.empty() ? bound[member.id] : member.proxy}});
                }
    for (const auto &id : dirty)
        persist(fleets.at(id));
    std::set<std::string> open;
    for (const auto &[_, state] : fleets)
        for (const auto &member : state.members)
            if (state.fleet.direct() || !routes(member.id).empty())
                open.insert(member.id);
    changed |= open != routable;
    routable = std::move(open);
    if (changed) { // a new way out may allow provisioning right now
        chained = 0;
        remoteDue = true;
    }
}

// Runs the address check on the remote worker; the answer comes back as a control job.
void Reconciler::askCheckAddress() {
    hooks.checkUrl([this, post = hooks.post](bool reachable) {
        post([this, reachable] { checkAddress = reachable ? CheckAddress::Reachable : CheckAddress::Unreachable; });
    });
}

std::set<std::string> Reconciler::suspendedMembers() const {    std::set<std::string> result;
    for (const auto &[_, state] : fleets) {
        const bool stop = state.fleet.recovery(config.defaults).onFailure == "stop";
        for (const auto &member : state.members)
            if (!member.failure.empty() && (stop || !successorOf(state, member.id)))
                result.insert(member.id);
    }
    return result;
}

void Reconciler::pulse() {
    if (!*alive)
        return;
    if (localDue || now() >= nextLocal)
        local();
    for (const auto &[_, at] : verifyAfter)
        remoteDue |= at && at <= now();
    if (busy || fleets.empty())
        return;
    if (now() < nextRemote && !(remoteDue && !backoff))
        return;
    observeRemote();
}
} // namespace anydrip
