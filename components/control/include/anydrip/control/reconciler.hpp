#pragma once
#include "anydrip/control/fleet/binding.hpp"
#include "anydrip/control/fleet/health.hpp"
#include "anydrip/control/fleet/planner.hpp"
#include "anydrip/control/fleet/status.hpp"
#include "anydrip/core/metrics.hpp"
#include "anydrip/storage/database.hpp"
#include <asio.hpp>
#include <unordered_map>

namespace anydrip {
struct ReconcilerConfig {
    FleetDefaults defaults;
    std::string routerUrl, inputUrl; // this app's own 9Router and input relay: never a fleet upstream
    Tick intervalMs = 0, backoffMs = 0, backoffMaxMs = 0, verifyMs = 0, applyTimeoutMs = 0;
    int routerTimeoutMs = 0, latencySamples = 0, probeTimeoutMs = 20000;
    // Per-exit free-quota pacing and the whole-pool 429 storm detector (see traffic.cpp).
    int dailyBudget = 0, hourlyBudget = 0, budgetReserve = 0, stormPercent = 0, stormMinExits = 0;
    Tick stormWindowMs = 0;
    static ReconcilerConfig from(const Settings &settings, const std::string &routerUrl);
};

struct ReconcilerHooks {
    std::function<void(std::function<void()>)> post; // back to the owning thread
    std::function<void(std::string area, std::string event, J meta)> log;
    // Calls the fleet's chat endpoint through the bridge like 9Router would, naming the member to
    // prove; the answer arrives as an outcome attributed to that member. A real request is what
    // tells a usable member from one whose exit address the AI service refuses (429).
    std::function<void(std::string fleetId, std::string memberId, std::string header, std::string kind,
                       std::string model)>
        probe;
    // Calls proxy.checkUrl with no proxy and no fleet traffic; the answer decides whether the
    // service or the proxies are down. Runs on a worker, never on the owning thread.
    std::function<void(std::function<void(bool reachable)>)> checkUrl;
};

struct MemberRef {
    const FleetState *fleet = nullptr;
    const Member *member = nullptr;
    explicit operator bool() const { return member; }
};

// The one loop that keeps fleets true: observe -> plan -> act. Every method runs on the
// owning thread; only 9Router calls run on the remote worker, one cycle at a time.
class Reconciler {
  public:
    Reconciler(Database &db, Supply &supply, std::string bridgeBase, ReconcilerHooks hooks);
    ~Reconciler();
    Reconciler(const Reconciler &) = delete;
    Reconciler &operator=(const Reconciler &) = delete;

    void configure(const ReconcilerConfig &config);
    void pulse();
    void trigger();     // local facts changed, re-read on the next pulse
    void kick();        // run a due local pass and remote cycle now, without waiting for the pulse
    void refresh();     // re-read them now
    void stop();

    // User commands.
    J list() const;
    J save(const J &body);
    J remove(const std::string &id);
    J setEnabled(const std::string &id, bool enabled);
    J retry(const std::string &id);
    void adopt(FleetState state); // migration of stored data

    // Traffic.
    const FleetDefaults &defaults() const { return config.defaults; }
    const FleetState *fleet(const std::string &fleetId) const;
    MemberRef find(const std::string &memberId) const;
    // Routes as of the last local pass; a reference so per-request selection copies nothing.
    const std::vector<std::string> &routes(const std::string &memberId) const;
    const std::string &key(const std::string &memberId) const;       // upstream key from the environment
    const std::string &authority(const std::string &fleetId) const;  // host:port of the fleet upstream
    double latency(const std::string &memberId) const; // average of recent successful calls, 0 when unmeasured
    bool stopped(const std::string &memberId) const; // broken and waiting for the operator
    void used(const std::string &memberId, const std::string &proxy);
    void blocked(const std::string &memberId);
    // The exit already spent this day's (or this hour's) request budget: it is left out of the pool
    // until its quota window turns over, instead of sending a request the service would refuse.
    bool budgetExhausted(const std::string &memberId) const;
    void outcome(const std::string &memberId, const OutputOutcome &outcome);
    void routeFailed(const std::string &memberId, const std::string &proxy);
    void routeReady(const std::string &proxy);

    // Views.
    J summaries() const;
    J problems() const;
    J routerFacts() const; // {reachable,authenticated,error}

  private:
    struct Job; // one planned batch of writes
    struct MemberBudget {
        Tick day = 0;
        int used = 0;
        std::deque<Tick> recent; // requests in the last hour
    };
    void chargeMember(const std::string &memberId, Tick at);
    // True while the provided gate refuses most exits at once: that is the request shape, not
    // every exit's quota, so quota marking stops and one warning is logged.
    bool noteQuotaRefusal(const std::string &fleetId, const std::string &memberId);
    void refreshProviderProbe();
    void local();
    void observeRemote();
    void planned(int status, const std::string &error, std::shared_ptr<const RouterSnapshot> seen);
    void applied(std::shared_ptr<Job> job);
    void applyRemote(std::shared_ptr<Job> job); // the writes, on the remote worker
    void verify();
    void verifyMembers(const std::set<std::string> &ready);
    bool promoteReady(FleetState &state, const std::set<std::string> &ready);
    void blame(const std::string &memberId, const OutputOutcome &result);
    bool takeProof(FleetState &state, Member &member, const OutputOutcome &outcome);
    void finishRemovals(const RemotePlan &plan);
    void backOff();
    void askCheckAddress(); // on the remote worker; the answer returns to the owning thread
    // Runs one half of a cycle; whatever it throws, the loop stays alive and retries. A step
    // that throws must not leave `busy` set, or nothing would ever be observed again.
    template <class Step> void finishStep(Step step) {
        try {
            step();
        } catch (const std::exception &error) {
            stepFailed(error.what());
        } catch (...) {
            stepFailed("Lỗi không xác định khi cập nhật nhóm provider.");
        }
    }
    void stepFailed(const std::string &error);
    StatusFacts facts(const FleetState &state) const;
    J status(const FleetState &state) const;
    FleetState &required(const std::string &id);
    Member *memberById(const std::string &memberId, FleetState **fleet = nullptr);
    void rebuildMemberIndex();
    void persist(const FleetState &state);
    void changedByUser(FleetState &state);
    std::set<std::string> suspendedMembers() const;

    Database &db;
    Supply &supply;
    std::string bridgeBase;
    ReconcilerHooks hooks;
    ReconcilerConfig config;
    Fleets fleets;
    std::unordered_map<std::string_view, std::pair<FleetState *, Member *>> memberIndex;
    std::map<std::string, std::vector<std::string>> routeCache; // member -> routes at the last local pass
    std::set<std::string> usedDirty; // per-request fleets whose last-used proxy needs a write
    std::set<std::string> routable; // members that had a way out at that pass
    std::unique_ptr<asio::thread_pool> remote;
    std::shared_ptr<std::atomic_bool> alive = std::make_shared<std::atomic_bool>(true);
    std::set<std::string> provisioned, foreign; // fleet ids
    std::set<std::string> readyFleets;          // fleets whose 9Router resources were in sync at the last observe
    std::map<std::string, Tick> verifyAfter; // member -> earliest next probe
    std::map<std::string, Tick> probesInFlight; // member -> when its current probe started
    ProviderProbe providerProbeCache;
    std::string providerProbeKey;
    bool providerProbeSet = false;
    std::map<std::string, std::size_t> appliedKeys; // fleet -> hash of the credential written this run
    std::map<std::string, int> writeErrors;         // fleet -> consecutive rejected writes
    std::map<std::string, std::deque<Tick>> latencies;
    std::map<std::string, MemberBudget> budgets;                       // member -> request ledger
    std::map<std::string, std::deque<std::pair<Tick, std::string>>> quotaRefusals; // fleet -> 429 exits
    Tick gateSuspectUntil = 0;
    mutable std::map<std::string, std::string> memberKeys;      // member -> upstream key
    mutable std::map<std::string, std::string> fleetAuthorities; // fleet -> host:port
    std::set<std::string> dirtyPersist; // fleets whose counters changed since the last local pass
    // In-memory traffic facts since process start, for switching and deadtime diagnostics.
    struct FleetTraffic {
        Tick requests = 0, ok = 0, failed = 0, failovers = 0, switches = 0;
        DurationHistogram failover, ttfb;
    };
    std::map<std::string, FleetTraffic> traffic;      // fleet id -> traffic facts
    std::map<std::string, Tick> memberFailovers;      // member id -> times it failed over to another member
    std::map<std::string, std::deque<Tick>> ttfbSamples; // member id -> recent successful TTFB samples
    int routerStatus = -1, chained = 0;
    std::string routerError;
    Tick nextRemote = 0, nextLocal = 0, nextVerify = 0, backoff = 0;
    bool busy = false, localDue = true, remoteDue = true, observed = false, askedCheck = false;
    bool urgent = false;
    CheckAddress checkAddress = CheckAddress::Unknown;
};
} // namespace anydrip
