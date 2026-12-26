#pragma once
#include "anydrip/proxy/state.hpp"
#include "anydrip/proxy/supply_config.hpp"
#include "anydrip/storage/database.hpp"
#include <asio.hpp>

namespace anydrip {
struct ProxyView {
    std::string url, protocol;
    ProxyState state = ProxyState::Unchecked;
    std::string reason;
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
    void setNeed(int proxies); // sum of what enabled fleets need, without reserve
    void pulse();
    void stop(); // stop scheduling and join workers

    std::vector<ProxyView> views() const; // best first
    void retryNow();                      // user asked: search again without waiting
    void recheck(const std::string &url); // someone needs fresh evidence about this proxy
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
    bool probeConfigured() const { return !config.probeUrl.empty(); }
    bool hasSources() const;
    bool hasCandidates() const;            // something is still worth checking or fetching
    Admission admission() const { return config.policy.admission; }
    int usableCount() const;

  private:
    ProxyPolicy policy() const;
    void persist(const ProxyRecord &record);
    void persistSource(const std::string &name);
    // local: an entry typed in by hand; loopback: a trusted loopback source may list them.
    int ingest(const std::string &text, const std::string &source, const std::string &scheme, bool local,
               bool loopback = false);
    bool makeRoom();
    void fetchDue();
    void fetchFinished(const std::string &name, const std::string &revision, std::string data, std::string error);
    void checkDue();
    void startCheck(const ProxyRecord &record);
    void searchNow(); // forget the backoff: something relevant changed
    void searchFellShort();
    void checkFinished(const std::string &url, Tick addedAt, const ProxyCheck &check);

    Database &db;
    std::string sourcesDir;
    SupplyHooks hooks;
    SupplyConfig config;
    std::map<std::string, ProxyRecord> records;
    std::map<std::string, J> feeds;
    std::set<std::string> checking, fetching;
    std::deque<Tick> checkedRecently;
    std::unique_ptr<asio::thread_pool> checkWorkers, fetchWorkers;
    std::vector<std::unique_ptr<asio::thread_pool>> retiredWorkers;
    std::shared_ptr<std::atomic_bool> alive = std::make_shared<std::atomic_bool>(true);
    int need = 0, roundStarted = 0;
    Tick backoff = 0, pausedUntil = 0;
};
} // namespace anydrip
