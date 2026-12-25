#pragma once
#include "anydrip/control/fleet/binding.hpp"
#include "anydrip/control/fleet/health.hpp"
#include "anydrip/control/fleet/planner.hpp"
#include "anydrip/control/fleet/status.hpp"
#include "anydrip/storage/database.hpp"
#include <asio.hpp>

namespace anydrip {
struct ReconcilerConfig {
    FleetDefaults defaults;
    std::string routerUrl;
    Tick intervalMs = 0, backoffMs = 0, backoffMaxMs = 0, verifyMs = 0, applyTimeoutMs = 0;
    int routerTimeoutMs = 0, latencySamples = 0;
    static ReconcilerConfig from(const Settings &settings, const std::string &routerUrl);
};

struct ReconcilerHooks {
    std::function<void(std::function<void()>)> post; // back to the owning thread
    std::function<void(std::string area, std::string event, J meta)> log;
    // Calls GET /bridge/<member>/v1/models like 9Router would; the answer arrives as an outcome.
    std::function<void(std::string memberId, std::string header)> probe;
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
    void refresh();     // re-read them now
    void stop();

    // User commands.
    J list() const;
    J save(const J &body);
    J remove(const std::string &id);
    J setEnabled(const std::string &id, bool enabled);
    J retry(const std::string &id);
    void adopt(FleetState state); // migration of stored data
    void adoptCombos(const J &journal, const std::set<std::string> &memberIds);

    // Traffic.
    MemberRef find(const std::string &memberId) const;
    std::vector<std::string> routes(const std::string &memberId) const;
    bool stopped(const std::string &memberId) const; // broken and waiting for the operator
    void used(const std::string &memberId, const std::string &proxy);
    void blocked(const std::string &memberId);
    void outcome(const std::string &memberId, const OutputOutcome &outcome);
    void routeFailed(const std::string &memberId, const std::string &proxy);
    void routeReady(const std::string &proxy);

    // Views.
    J summaries() const;
    J problems() const;
    J routerFacts() const; // {reachable,authenticated,error}

  private:
    struct Job; // one planned batch of writes
    void local();
    void observeRemote();
    void planned(int status, const std::string &error, std::shared_ptr<const RouterSnapshot> seen);
    void applied(std::shared_ptr<Job> job);
    void verify();
    void verifyMembers(const std::set<std::string> &ready);
    bool takeProof(FleetState &state, Member &member, const OutputOutcome &outcome);
    void finishRemovals(const RemotePlan &plan);
    void backOff();
    // Runs one half of a cycle; whatever it throws, the loop stays alive and retries.
    template <class Step> void finishStep(Step step) {
        try {
            step();
        } catch (const std::exception &error) {
            stepFailed(error.what());
        }
    }
    void stepFailed(const std::string &error);
    StatusFacts facts(const FleetState &state) const;
    J status(const FleetState &state) const;
    FleetState &required(const std::string &id);
    Member *memberById(const std::string &memberId, FleetState **fleet = nullptr);
    void persist(const FleetState &state);
    void persistLedgers();
    void changedByUser(FleetState &state);
    std::set<std::string> suspendedMembers() const;

    Database &db;
    Supply &supply;
    std::string bridgeBase;
    ReconcilerHooks hooks;
    ReconcilerConfig config;
    Fleets fleets;
    Ledgers ledgers;
    std::vector<ProxyView> views;   // supply as of the last local pass
    std::set<std::string> routable; // members that had a way out at that pass
    std::unique_ptr<asio::thread_pool> remote;
    std::shared_ptr<std::atomic_bool> alive = std::make_shared<std::atomic_bool>(true);
    std::set<std::string> provisioned, foreign;
    std::map<std::string, Tick> verifyAfter; // member -> earliest next probe
    std::map<std::string, std::size_t> appliedKeys; // member -> hash of the key written this run
    std::map<std::string, int> writeErrors;         // member -> consecutive rejected writes
    std::map<std::string, std::deque<Tick>> latencies;
    int routerStatus = -1, chained = 0;
    std::string routerError;
    Tick nextRemote = 0, nextLocal = 0, nextVerify = 0, backoff = 0;
    bool busy = false, localDue = true, remoteDue = true, observed = false;
};
} // namespace anydrip
