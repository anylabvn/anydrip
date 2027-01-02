#include "anydrip/proxy/supply.hpp"

namespace anydrip {
namespace {
constexpr Tick minuteMs = 60000; // window of the published check rate
} // namespace

Supply::Supply(Database &store, std::string dir, SupplyHooks callbacks)
    : db(store), sourcesDir(std::move(dir)), hooks(std::move(callbacks)),
      persistWorkers(std::make_unique<asio::thread_pool>(1)) {
    const J proxies = db.all("proxy:"), lists = db.all("source:");
    for (const auto &[url, stored] : proxies.items())
        records.emplace(url, ProxyRecord::from(url, stored));
    for (const auto &[name, stored] : lists.items())
        feeds.emplace(name, stored);
}

Supply::~Supply() { stop(); }

void Supply::stop() {
    *alive = false;
    for (auto *workers : {&checkWorkers, &fetchWorkers}) {
        if (*workers) {
            (*workers)->stop();
            (*workers)->join();
            workers->reset();
        }
    }
    for (auto &retired : retiredWorkers) {
        {
            std::lock_guard lock(*retired.mutex);
            *retired.cancel = true;
        }
        retired.cv->notify_all();
    }
    for (auto &retired : retiredWorkers)
        if (retired.done.valid())
            retired.done.wait();
    retiredWorkers.clear();
    if (persistWorkers) {
        std::promise<void> drained;
        asio::post(*persistWorkers, [&] { drained.set_value(); });
        drained.get_future().wait();
    }
    try {
        flushDirtySync();
    } catch (...) {
    }
    if (persistWorkers) {
        persistWorkers->stop();
        persistWorkers->join();
        persistWorkers.reset();
    }
}

void Supply::configure(const SupplyConfig &next) {
    retiredWorkers.erase(std::remove_if(retiredWorkers.begin(), retiredWorkers.end(),
        [](RetiredPool &r) {
            return r.done.valid() && r.done.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        }), retiredWorkers.end());
    auto resize = [&](std::unique_ptr<asio::thread_pool> &workers, int before, int after) {
        if (workers && before == after)
            return;
        // Running and already queued jobs finish on the old pool; a reaper joins it once drained.
        if (workers) {
            RetiredPool retired;
            retired.pool = std::shared_ptr<asio::thread_pool>(std::move(workers));
            auto pool = retired.pool;
            auto mutex = retired.mutex;
            auto cv = retired.cv;
            auto cancel = retired.cancel;
            retired.done = std::async(std::launch::async, [pool, mutex, cv, cancel, threads = before] {
                if (threads > 0) {
                    bool drained = false;
                    asio::post(*pool, [&] {
                        {
                            std::lock_guard lock(*mutex);
                            drained = true;
                        }
                        cv->notify_all();
                    });
                    std::unique_lock lock(*mutex);
                    cv->wait(lock, [&] { return drained || *cancel; });
                }
                pool->stop();
                pool->join();
            });
            retiredWorkers.push_back(std::move(retired));
        }
        workers = std::make_unique<asio::thread_pool>(after);
    };
    resize(checkWorkers, config.checkConcurrency, next.checkConcurrency);
    resize(fetchWorkers, config.fetchConcurrency, next.fetchConcurrency);
    config = next;
    scanConcurrency = std::max(1, next.checkConcurrency);
    scanWindowAt = 0;
    scanWindowDone = 0;
    scanRate = 0;
    policyDirty = true;
    invalidate();
    searchNow();
}

void Supply::setProviderProbe(ProviderProbe probe) {
    if (probe == providerProbe)
        return;
    providerProbe = std::move(probe);
    invalidate();
    searchNow();
}

void Supply::setNeed(int proxies) {
    proxies = std::max(0, proxies);
    if (proxies > need)
        searchNow();
    if (proxies != need)
        scanDirty = true;
    need = proxies;
}

void Supply::searchNow() {
    backoff = pausedUntil = 0;
    roundStarted = 0;
}

void Supply::searchFellShort() {
    roundStarted = 0;
    // Unchecked candidates still waiting are not a shortage: keep scanning them without a pause.
    const auto &rules = policy();
    const auto at = epoch();
    const bool waiting = std::any_of(records.begin(), records.end(), [&](const auto &row) {
        const auto &record = row.second;
        return classify(record, rules, at).state == ProxyState::Unchecked &&
               (!record.checkedAt || at - record.checkedAt >= config.backoffMs);
    });
    if (waiting) {
        backoff = 0;
        pausedUntil = 0;
        scanDirty = true;
        return;
    }
    backoff = backoff ? std::min(backoff * 2, config.backoffMaxMs) : config.backoffMs;
    pausedUntil = now() + backoff;
}

const ProxyPolicy &Supply::policy() const {
    if (!policyDirty)
        return policyCache;
    policyCache = config.policy;
    policyCache.trustedSources.clear();
    for (const auto &[name, feed] : feeds)
        if (feed.value("trusted", false))
            policyCache.trustedSources.insert(name);
    policyDirty = false;
    return policyCache;
}

void Supply::invalidate() {
    scanDirty = usableDirty = viewsDirty = snapshotDirty = candidatesDirty = true;
}

void Supply::persist(const ProxyRecord &record) { db.put("proxy:" + record.url, record.json()); }
void Supply::persistLater(const ProxyRecord &record) { dirtyRecords.insert(record.url); }
void Supply::flushDirty() {
    if (dirtyRecords.empty())
        return;
    std::vector<std::pair<std::string, ProxyRecord>> rows;
    rows.reserve(dirtyRecords.size());
    for (const auto &url : dirtyRecords)
        if (const auto it = records.find(url); it != records.end())
            rows.emplace_back("proxy:" + url, it->second);
    dirtyRecords.clear();
    if (rows.empty())
        return;
    if (persistWorkers && *alive) {
        asio::post(*persistWorkers, [rows = std::move(rows), &db = db]() mutable {
            try {
                db.transaction([&] {
                    for (auto &[key, record] : rows)
                        db.put(std::move(key), record.json());
                });
            } catch (...) {
            }
        });
        return;
    }
    db.transaction([&] {
        for (auto &[key, record] : rows)
            db.put(std::move(key), record.json());
    });
}

void Supply::flushDirtySync() {
    if (dirtyRecords.empty())
        return;
    db.transaction([&] {
        for (const auto &url : dirtyRecords)
            if (const auto it = records.find(url); it != records.end())
                persist(it->second);
    });
    dirtyRecords.clear();
}
void Supply::persistSource(const std::string &name) { db.put("source:" + name, feeds.at(name)); }

const std::vector<ProxyView> &Supply::views() const {
    const auto steady = now();
    if (!viewsDirty && steady < viewsUntil)
        return viewsCache;
    const auto &rules = policy();
    const auto at = epoch();
    viewRows.clear();
    viewRows.reserve(records.size());
    for (const auto &[_, record] : records)
        viewRows.push_back(&record);
    std::sort(viewRows.begin(), viewRows.end(), [](const ProxyRecord *a, const ProxyRecord *b) {
        const int qa = a->quality(), qb = b->quality();
        if (qa != qb)
            return qa > qb;
        const int la = a->latency(), lb = b->latency();
        if (la != lb)
            return la < lb;
        return a->url < b->url;
    });
    const std::size_t count = viewRows.size();
    viewsCache.resize(count);
    Tick until = steady + scanCapMs;
    for (std::size_t i = 0; i < count; ++i) {
        const auto *record = viewRows[i];
        const auto verdict = classify(*record, rules, at);
        const bool failing = record->failures > 0 || record->cooldownUntil > at || record->quarantined;
        const bool probeFailed = record->failures > 0 || record->quarantined || record->error == "rate_limited";
        auto &view = viewsCache[i];
        view.url = record->url;
        view.protocol.assign(record->url, 0, record->url.find(':'));
        view.exitIp = record->exitIp;
        view.state = verdict.state;
        view.reason = verdict.reason;
        view.checkedAt = record->checkedAt;
        view.failing = failing;
        view.probeFailed = probeFailed;
        const auto tags = tagsOf(*record, rules, at);
        view.quota = tags.quota;
        view.recoverAt = tags.recoverAt;
        const Tick expires = verdict.state == ProxyState::Usable ? record->verifiedAt + rules.freshMs
                              : verdict.state == ProxyState::Cooling ? record->cooldownUntil
                                                                     : 0;
        if (expires > at)
            until = std::min(until, steady + expires - at);
    }
    viewsUntil = until;
    viewsDirty = false;
    return viewsCache;
}

int Supply::usableCount() const {
    const auto steady = now();
    if (!usableDirty && steady < usableUntil)
        return usableCache;
    const auto &rules = policy();
    const auto at = epoch();
    int usable = 0;
    Tick until = steady + scanCapMs;
    for (const auto &[_, record] : records) {
        if (classify(record, rules, at).state != ProxyState::Usable)
            continue;
        ++usable;
        const Tick expires = record.verifiedAt + rules.freshMs;
        if (expires > at)
            until = std::min(until, steady + expires - at);
    }
    usableCache = usable;
    usableUntil = until;
    usableDirty = false;
    return usable;
}

bool Supply::hasSources() const {
    return std::any_of(feeds.begin(), feeds.end(),
                       [](const auto &feed) { return feed.second.value("enabled", true); });
}

bool Supply::hasCandidates() const {
    if (!checking.empty() || !fetching.empty())
        return true;
    const auto steady = now();
    if (!candidatesDirty && steady < candidatesUntil)
        return candidatesCache;
    const auto &rules = policy();
    const auto at = epoch();
    Tick until = steady + scanCapMs;
    bool found = false;
    for (const auto &[url, record] : records) {
        const auto state = classify(record, rules, at).state;
        if (state == ProxyState::Unchecked || state == ProxyState::Stale || record.due) {
            found = true;
            break;
        }
        const Tick expires = state == ProxyState::Usable ? record.verifiedAt + rules.freshMs
                              : state == ProxyState::Cooling ? record.cooldownUntil
                                                             : 0;
        if (expires > at)
            until = std::min(until, steady + expires - at);
    }
    candidatesCache = found;
    candidatesUntil = found ? steady + scanCapMs : until;
    candidatesDirty = false;
    return found;
}

void Supply::trafficFailure(const std::string &url, int threshold, Tick cooldownMs) {
    auto it = records.find(url);
    if (it == records.end())
        return;
    applyTrafficFailure(it->second, threshold, cooldownMs, epoch());
    invalidate();
    persistLater(it->second);
    hooks.changed();
}

void Supply::trafficSuccess(const std::string &url) {
    auto it = records.find(url);
    if (it == records.end())
        return;
    const bool proved = !it->second.quotaAt;
    if (!it->second.trafficFailures && !proved)
        return;
    applyTrafficSuccess(it->second, epoch());
    invalidate();
    persistLater(it->second);
}

void Supply::retryNow() {
    searchNow();
    invalidate();
    fetchDue();
    checkDue();
}

void Supply::recheck(const std::string &url) { recheckMany({url}); }

void Supply::recheckMany(const std::vector<std::string> &urls) {
    bool changed = false;
    for (const auto &url : urls) {
        const auto it = records.find(url);
        if (it == records.end() || checking.contains(url) || it->second.due)
            continue;
        it->second.due = true;
        changed = true;
    }
    if (!changed)
        return;
    scanDirty = true;
    candidatesDirty = true;
    checkDue();
}

void Supply::suspectAll(Tick quietMs) {
    const auto &rules = policy();
    const auto at = epoch();
    bool marked = false;
    db.transaction([&] {
        for (auto &[_, record] : records)
            if (!record.blocked && admitted(record, rules) && record.verifiedAt && at - record.checkedAt >= quietMs) {
                record.due = true;
                persist(record);
                marked = true;
            }
    });
    if (marked) {
        scanDirty = true;
        candidatesDirty = true;
        checkDue();
    }
}

void Supply::pulse() {
    if (!*alive || !checkWorkers)
        return;
    flushDirty();
    while (!checkedRecently.empty() && checkedRecently.front() <= now() - minuteMs)
        checkedRecently.pop_front();
    fetchDue();
    checkDue();
}

J Supply::snapshot() const {
    const auto steady = now();
    if (snapshotDirty || steady >= snapshotUntil) {
        const auto &rules = policy();
        const auto at = epoch();
        std::map<std::string, int> byState, byProtocol, bySource, usableByProtocol;
        int usable = 0, alivePool = 0, quotaPool = 0, coolingPool = 0, blockedPool = 0;
        Tick nextRecover = 0;
        Tick until = steady + scanCapMs;
        for (const auto &[url, record] : records) {
            const auto state = classify(record, rules, at).state;
            const auto protocol = record.protocolView();
            if (state == ProxyState::Usable) {
                ++usable;
                ++usableByProtocol[std::string(protocol)];
            }
            const auto tags = tagsOf(record, rules, at);
            alivePool += tags.alive;
            quotaPool += tags.quota;
            coolingPool += tags.cooling;
            blockedPool += tags.blocked;
            if ((tags.cooling || tags.blocked) && tags.recoverAt > at &&
                (!nextRecover || tags.recoverAt < nextRecover))
                nextRecover = tags.recoverAt;
            ++byState[stateName(state)];
            ++byProtocol[std::string(protocol)];
            for (const auto &name : record.sources)
                ++bySource[name];
            const Tick expires = state == ProxyState::Usable ? record.verifiedAt + rules.freshMs
                                  : state == ProxyState::Cooling ? record.cooldownUntil
                                                                 : 0;
            if (expires > at)
                until = std::min(until, steady + expires - at);
        }
        auto toJson = [](const std::map<std::string, int> &counts) {
            J table = J::object();
            for (const auto &[key, value] : counts)
                table[key] = value;
            return table;
        };
        snapshotTotal = int(records.size());
        snapshotUsable = usable;
        snapshotByState = toJson(byState);
        snapshotByProtocol = toJson(byProtocol);
        snapshotUsableByProtocol = toJson(usableByProtocol);
        snapshotBySource = toJson(bySource);
        snapshotPools = J{{"alive", alivePool},   {"quota", quotaPool},
                          {"cooling", coolingPool}, {"blocked", blockedPool},
                          {"nextRecoverAt", nextRecover}};
        snapshotUntil = until;
        snapshotDirty = false;
    }
    const int demand = need ? need + config.reserve : 0;
    return {{"total", snapshotTotal},
            {"usable", snapshotUsable},
            {"demand", demand},
            {"reserve", config.reserve},
            {"deficit", std::max(0, demand - snapshotUsable)},
            {"checking", checking.size()},
            {"byState", snapshotByState},
            {"byProtocol", snapshotByProtocol},
            {"usableByProtocol", snapshotUsableByProtocol},
            {"bySource", snapshotBySource},
            {"pools", snapshotPools},
            {"rates", {{"checkedPerMinute", checkedRecently.size()}}}};
}
} // namespace anydrip
