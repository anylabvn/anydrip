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
    // Calls GET /bridge/<fleet>/v1/models like 9Router would, naming the member to prove; the
    // answer arrives as an outcome attributed to that member.
    std::function<void(std::string fleetId, std::string memberId, std::string header)> probe;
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
    const FleetState *fleet(const std::string &fleetId) const;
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
    void applyRemote(std::shared_ptr<Job> job); // the writes, on the remote worker
    void verify();
    void verifyMembers(const std::set<std::string> &ready);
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
    void persist(const FleetState &state);
    void changedByUser(FleetState &state);
    std::set<std::string> suspendedMembers() const;

    Database &db;
    Supply &supply;
    std::string bridgeBase;
    ReconcilerHooks hooks;
    ReconcilerConfig config;
    Fleets fleets;
    std::vector<ProxyView> views;   // supply as of the last local pass
    std::set<std::string> routable; // members that had a way out at that pass
    std::unique_ptr<asio::thread_pool> remote;
    std::shared_ptr<std::atomic_bool> alive = std::make_shared<std::atomic_bool>(true);
    std::set<std::string> provisioned, foreign; // fleet ids
    std::map<std::string, Tick> verifyAfter; // fleet -> earliest next probe
    std::map<std::string, std::size_t> appliedKeys; // fleet -> hash of the credential written this run
    std::map<std::string, int> writeErrors;         // fleet -> consecutive rejected writes
    std::map<std::string, std::deque<Tick>> latencies;
    int routerStatus = -1, chained = 0;
    std::string routerError;
    Tick nextRemote = 0, nextLocal = 0, nextVerify = 0, backoff = 0;
    bool busy = false, localDue = true, remoteDue = true, observed = false, askedCheck = false;
    CheckAddress checkAddress = CheckAddress::Unknown;
};
} // namespace anydrip
