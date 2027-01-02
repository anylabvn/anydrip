#include "anydrip/control/reconciler.hpp"
#include "anydrip/core/settings.hpp"
#include "anydrip/gateway/opencode.hpp"
#include "anydrip/network/opencode_tls.hpp"

namespace anydrip {
namespace {
constexpr Tick localPeriodMs = 1000; // time-based state (cooldowns, freshness) is re-read this often

// The proxy pool checks a candidate through the AI service of the first enabled fleet that needs
// proxies and has no credential (its quota is per exit IP), so a 429 keeps the proxy out of the pool.
ProviderProbe buildProviderProbe(const FleetState &state, const FleetDefaults &defaults) {
    const auto &fleet = state.fleet;
    ProviderProbe probe;
    const bool anthropic = fleet.kind == "anthropic-compatible";
    const bool opencode = opencodeFree(fleet.baseUrl, fleet.noAuth());
    const auto baseUrl = opencode ? opencodeBaseUrl(fleet.baseUrl) : fleet.baseUrl;
    probe.url = baseUrl + (anthropic ? "/messages" : "/chat/completions");
    const J messages = J::array({{{"role", "user"}, {"content", "ping"}}});
    const J body = anthropic ? J{{"model", fleet.models.front()}, {"max_tokens", 1}, {"messages", messages}}
                             : J{{"model", fleet.models.front()}, {"max_tokens", 1}, {"stream", false},
                                  {"messages", messages}};
    probe.body = opencode ? opencodeBody(dump(body)) : dump(body);
    if (opencode) {
        probe.freshSession = true;
        probe.headers = opencodeHeaders("", opencodeUserAgent(fleet.userAgent));
    } else if (!fleet.userAgent.empty()) {
        probe.headers.emplace_back("User-Agent", fleet.userAgent);
    }
    probe.rateLimitWaitMs = Tick(fleet.recovery(defaults).rateLimitWaitSec) * 1000;
    return probe;
}
}

ReconcilerConfig ReconcilerConfig::from(const Settings &settings, const std::string &routerUrl) {
    constexpr Tick second = 1000;
    ReconcilerConfig c;
    c.defaults = FleetDefaults::from(settings);
    c.routerUrl = routerUrl;
    const auto gatewayPort = settings.integer("system.gatewayPort");
    if (gatewayPort > 0)
        c.inputUrl = "http://127.0.0.1:" + std::to_string(gatewayPort);
    c.intervalMs = settings.integer("fleet.reconcileSec") * second;
    c.backoffMs = settings.integer("fleet.backoffMs");
    c.backoffMaxMs = settings.integer("fleet.backoffMaxSec") * second;
    c.verifyMs = settings.integer("fleet.verifySec") * second;
    c.applyTimeoutMs = settings.integer("fleet.applyTimeoutSec") * second;
    c.routerTimeoutMs = settings.integer("router.apiTimeoutMs");
    c.latencySamples = settings.integer("system.recentItems");
    c.probeTimeoutMs = settings.integer("fleet.probeTimeoutSec") * second;
    c.dailyBudget = settings.integer("fleet.dailyBudget");
    c.hourlyBudget = settings.integer("fleet.hourlyBudget");
    c.budgetReserve = settings.integer("fleet.budgetReserve");
    c.stormPercent = settings.integer("fleet.stormPercent");
    c.stormMinExits = settings.integer("fleet.stormMinExits");
    c.stormWindowMs = settings.integer("fleet.stormWindowSec") * second;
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
    rebuildMemberIndex();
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
    readyFleets.clear();
    backoff = nextRemote = 0;
    localDue = remoteDue = true;
    providerProbeSet = false;
}

void Reconciler::trigger() {
    // Coalesced into the next pulse: a burst of proxy checks must not rebuild the fleet per check.
    localDue = true;
}

void Reconciler::kick() {
    if (!*alive)
        return;
    if (localDue)
        local();
    if (!busy && !fleets.empty() && remoteDue && !backoff)
        observeRemote();
}

void Reconciler::refresh() { local(); }

void Reconciler::refreshProviderProbe() {
    const FleetState *selected = nullptr;
    std::string key;
    for (const auto &[id, state] : fleets) {
        const auto &fleet = state.fleet;
        if (state.removing || !fleet.enabled || fleet.direct() || !fleet.noAuth() || fleet.models.empty() ||
            fleet.baseUrl.empty())
            continue;
        selected = &state;
        key = id + '\n' + fleet.kind + '\n' + fleet.baseUrl + '\n' + fleet.models.front() + '\n' +
              fleet.userAgent + '\n' + std::to_string(fleet.recovery(config.defaults).rateLimitWaitSec);
        break;
    }
    if (providerProbeSet && key == providerProbeKey)
        return;
    providerProbeSet = true;
    providerProbeKey = std::move(key);
    providerProbeCache = selected ? buildProviderProbe(*selected, config.defaults) : ProviderProbe{};
    supply.setProviderProbe(providerProbeCache);
}

void Reconciler::local() {
    localDue = false;
    nextLocal = now() + localPeriodMs;
    memberKeys.clear();
    fleetAuthorities.clear();
    bool changed = false;
    std::set<std::string> dirty;
    for (auto &[id, state] : fleets) {
        fleetAuthorities[id] = upstreamAuthority(state.fleet.baseUrl);
        for (const auto &member : state.members)
            memberKeys[member.id] = env(memberKeyEnv(state.fleet, member.index).c_str());
        if (syncMembers(state))
            dirty.insert(id);
        for (auto &member : state.members) {
            const auto before = member.health.circuit;
            expireHealth(member.health, epoch());
            if (before != member.health.circuit)
                dirty.insert(id);
        }
    }
    rebuildMemberIndex();
    refreshProviderProbe();
    supply.setNeed(proxyNeed(fleets));
    bool needsProxies = false;
    for (const auto &[_, state] : fleets)
        if (!state.removing && !state.fleet.direct()) {
            needsProxies = true;
            break;
        }
    static const std::vector<ProxyView> noProxies;
    const auto &seen = needsProxies ? supply.views() : noProxies; // cached by the supply; valid for this pass
    ReplaceFacts facts{writeErrors, provisioned, epoch(), supply.probeConfigured(), config.backoffMs,
                       config.backoffMaxMs, checkAddress};
    if (replaceMembers(fleets, seen, facts, config.defaults)) {
        changed = true;
        for (const auto &[id, _] : fleets)
            dirty.insert(id);
    }
    rebuildMemberIndex();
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
    std::vector<std::string> rechecks;
    for (const auto &[_, state] : fleets)
        for (const auto &member : state.members)
            if (member.recheck)
                rechecks.push_back(member.proxy);
    if (!rechecks.empty())
        supply.recheckMany(rechecks);
    std::map<std::string, std::string> bound;
    for (const auto &[_, state] : fleets)
        for (const auto &member : state.members)
            bound[member.id] = member.proxy;
    if (bindProxies(fleets, seen, config.defaults))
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
    for (const auto &id : dirtyPersist)
        if (const auto found = fleets.find(id); found != fleets.end())
            persist(found->second);
    dirtyPersist.clear();
    for (const auto &id : usedDirty)
        if (const auto found = fleets.find(id); found != fleets.end())
            persist(found->second);
    usedDirty.clear();
    routeCache = allRoutes(fleets, seen);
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
    const auto at = now();
    for (auto it = verifyAfter.begin(); it != verifyAfter.end();) {
        if (it->second && it->second <= at) {
            remoteDue = true;
            it = verifyAfter.erase(it);
        } else {
            ++it;
        }
    }
    // Member probes call the fleet's own bridge, not 9Router: a 9Router outage or a slow observe
    // must not stop a successor from being proven or an unreachable one from being discarded.
    verifyMembers(readyFleets);
    if (busy || fleets.empty())
        return;
    if (now() < nextRemote && !(remoteDue && !backoff))
        return;
    observeRemote();
}
} // namespace anydrip
