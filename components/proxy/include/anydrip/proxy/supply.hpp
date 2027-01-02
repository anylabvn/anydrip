#pragma once
#include "anydrip/proxy/state.hpp"
#include "anydrip/proxy/supply_config.hpp"
#include "anydrip/storage/database.hpp"
#include <asio.hpp>
#include <condition_variable>
#include <future>
#include <mutex>
#include <unordered_set>

namespace anydrip {
struct ProxyView {
    std::string url, protocol, exitIp;
    bool quota = false;   // the AI service answered through it: it belongs to the quota pool
    Tick recoverAt = 0;   // cooling or blocked: when it is checked again
    ProxyState state = ProxyState::Unchecked;
    const char *reason = ""; // a literal from classify: no allocation per record
    Tick checkedAt = 0;   // last probe of this proxy
    bool failing = false;     // recent probes or live traffic could not use it
    bool probeFailed = false; // its own check failed, not only live traffic
};

struct SupplyHooks {
    std::function<void(std::function<void()>)> post; // runs a job on the owning thread
    std::function<void(std::string area, std::string event, J meta)> log;
    std::function<void()> changed;                   // usability of some proxy changed
};

// Proxy inventory driven by demand: it fetches, checks and admits until the demand
// plus reserve is covered, then only keeps what it has fresh. Single-threaded:
// every public method runs on the owning thread; network work runs on workers.
class Supply {
  public:
    Supply(Database &db, std::string sourcesDir, SupplyHooks hooks);
    ~Supply();
    Supply(const Supply &) = delete;
    Supply &operator=(const Supply &) = delete;

    void configure(const SupplyConfig &config);
    void setProviderProbe(ProviderProbe probe); // the AI service to check proxies with
    void setNeed(int proxies); // sum of what enabled fleets need, without reserve
    void pulse();
    void stop(); // stop scheduling and join workers

    // Best first. A reference to a cache rebuilt only when records, policy or time-based state change.
    const std::vector<ProxyView> &views() const;
    void retryNow();                      // user asked: search again without waiting
    void recheck(const std::string &url); // someone needs fresh evidence about this proxy
    void recheckMany(const std::vector<std::string> &urls); // batch: one scan for all of them
    // Something outside saw proxy errors: recheck admitted proxies not checked for quietMs.
    void suspectAll(Tick quietMs);
    void trafficFailure(const std::string &url, int threshold, Tick cooldownMs);
    void trafficSuccess(const std::string &url);

    J list(const J &query) const;          // {rows,total}
    int add(const std::string &text);      // explicit user add, admitted immediately
    int apply(const std::string &action, const J &ids); // check|allow|block|remove

    J sources() const;                     // rows with yield statistics
    void saveSource(const J &source);
    void removeSource(const std::string &name);
    void fetchSources(const std::string &name); // empty: all enabled

    J snapshot() const;                    // contract section 4, "supply"
    bool probeConfigured() const { return !config.probeUrl.empty() || (config.checkProvider && providerProbe.active()); }
    bool hasSources() const;
    bool hasCandidates() const;            // something is still worth checking or fetching
    Admission admission() const { return config.policy.admission; }
    int usableCount() const;

  private:
    // Upper bound on how long a cached scan may stand: a missed time-based event is still seen soon.
    static constexpr Tick scanCapMs = 5000;
    const ProxyPolicy &policy() const;
    void invalidate(); // records or policy changed: rescan and rebuild cached views
    void persist(const ProxyRecord &record);
    void persistLater(const ProxyRecord &record); // batched into the next pulse or stop
    void flushDirty();
    void flushDirtySync();
    void persistSource(const std::string &name);
    // local: an entry typed in by hand; loopback: a trusted loopback source may list them.
    int ingest(const std::string &text, const std::string &source, const std::string &scheme, bool local,
               bool loopback = false, int *added = nullptr);
    void fetchDue();
    void fetchFinished(const std::string &name, const std::string &revision, std::string data, std::string error);
    void checkDue();
    void startCheck(const ProxyRecord &record, bool provider);
    void noteScanRate(); // adapt the check concurrency to the throughput it buys
    void searchNow(); // forget the backoff: something relevant changed
    void searchFellShort();
    void checkFinished(const std::string &url, Tick addedAt, const ProxyCheck &check);

    Database &db;
    std::string sourcesDir;
    SupplyHooks hooks;
    SupplyConfig config;
    ProviderProbe providerProbe;
    mutable ProxyPolicy policyCache; // config + trusted sources, rebuilt when either changes
    mutable bool policyDirty = true;
    mutable std::vector<ProxyView> viewsCache;
    mutable std::vector<const ProxyRecord *> viewRows;
    mutable Tick viewsUntil = 0;
    mutable bool viewsDirty = true;
    mutable int usableCache = 0;
    mutable Tick usableUntil = 0;
    mutable bool usableDirty = true;
    // Usable proxies whose quota the AI service itself confirmed; a provider request is only spent
    // while fewer than demand (need + reserve) are confirmed.
    mutable int quotaConfirmedCache = 0;
    mutable bool snapshotDirty = true;
    mutable Tick snapshotUntil = 0;
    mutable int snapshotTotal = 0, snapshotUsable = 0;
    mutable J snapshotByState, snapshotByProtocol, snapshotUsableByProtocol, snapshotBySource;
    mutable J snapshotPools; // alive / quota / cooling / blocked counts
    mutable bool candidatesCache = false;
    mutable Tick candidatesUntil = 0;
    mutable bool candidatesDirty = true;
    Tick nextScanAt = 0;
    bool scanDirty = true;
    struct PendingCheck {
        std::string url;
        Tick checkedAt = 0;
        int kind = 0;
    };
    std::map<std::string, ProxyRecord> records;
    std::map<std::string, J> feeds;
    std::set<std::string> checking, fetching;
    std::set<std::string> confirming; // checking, with the provider request (quota proof) included
    std::unordered_set<std::string> dirtyRecords;
    std::vector<PendingCheck> keepQueue, spareQueue;
    std::size_t keepPos = 0, sparePos = 0;
    std::deque<Tick> checkedRecently;
    std::unique_ptr<asio::thread_pool> checkWorkers, fetchWorkers, persistWorkers;
    struct RetiredPool {
        std::shared_ptr<asio::thread_pool> pool;
        std::shared_ptr<std::mutex> mutex = std::make_shared<std::mutex>();
        std::shared_ptr<std::condition_variable> cv = std::make_shared<std::condition_variable>();
        std::shared_ptr<bool> cancel = std::make_shared<bool>(false);
        std::future<void> done;
    };
    std::vector<RetiredPool> retiredWorkers;
    std::shared_ptr<std::atomic_bool> alive = std::make_shared<std::atomic_bool>(true);
    int need = 0, roundStarted = 0;
    // Effective check concurrency: the configured value is the ceiling, a floor keeps a busy
    // network from starving the scan, and every window of completions nudges it up or down.
    int scanConcurrency = 1, scanWindowDone = 0;
    Tick scanWindowAt = 0;
    double scanRate = 0;
    Tick backoff = 0, pausedUntil = 0;
};
} // namespace anydrip
