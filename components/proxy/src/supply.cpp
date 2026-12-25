#include "anydrip/proxy/supply.hpp"

namespace anydrip {
namespace {
constexpr Tick minuteMs = 60000; // window of the published check rate

std::vector<std::string> sortedUrls(const std::map<std::string, ProxyRecord> &records) {
    std::vector<const ProxyRecord *> rows;
    for (const auto &[_, record] : records)
        rows.push_back(&record);
    std::sort(rows.begin(), rows.end(), [](const ProxyRecord *a, const ProxyRecord *b) {
        return std::tuple(-a->quality(), a->ms, a->url) < std::tuple(-b->quality(), b->ms, b->url);
    });
    std::vector<std::string> urls;
    for (const auto *row : rows)
        urls.push_back(row->url);
    return urls;
}
} // namespace

Supply::Supply(Database &store, std::string dir, SupplyHooks callbacks)
    : db(store), sourcesDir(std::move(dir)), hooks(std::move(callbacks)) {
    const J proxies = db.all("proxy:"), lists = db.all("source:");
    for (const auto &[url, stored] : proxies.items())
        records.emplace(url, ProxyRecord::from(url, stored));
    for (const auto &[name, stored] : lists.items())
        feeds.emplace(name, stored);
}

Supply::~Supply() { stop(); }

void Supply::stop() {
    *alive = false;
    for (auto *workers : {&checkWorkers, &fetchWorkers})
        if (*workers)
            retiredWorkers.push_back(std::move(*workers));
    for (auto &pool : retiredWorkers) {
        pool->stop();
        pool->join();
    }
    retiredWorkers.clear();
}

void Supply::configure(const SupplyConfig &next) {
    auto resize = [&](std::unique_ptr<asio::thread_pool> &workers, int before, int after) {
        if (workers && before == after)
            return;
        // Running jobs finish on the old pool; it is joined at shutdown.
        if (workers)
            retiredWorkers.push_back(std::move(workers));
        workers = std::make_unique<asio::thread_pool>(after);
    };
    resize(checkWorkers, config.checkConcurrency, next.checkConcurrency);
    resize(fetchWorkers, config.fetchConcurrency, next.fetchConcurrency);
    config = next;
    searchNow();
}

void Supply::setNeed(int proxies) {
    proxies = std::max(0, proxies);
    if (proxies > need)
        searchNow();
    need = proxies;
}

void Supply::searchNow() {
    backoff = pausedUntil = 0;
    roundStarted = 0;
}

void Supply::searchFellShort() {
    backoff = backoff ? std::min(backoff * 2, config.backoffMaxMs) : config.backoffMs;
    pausedUntil = now() + backoff;
    roundStarted = 0;
}

ProxyPolicy Supply::policy() const {
    ProxyPolicy result = config.policy;
    result.trustedSources.clear();
    for (const auto &[name, feed] : feeds)
        if (feed.value("trusted", false))
            result.trustedSources.insert(name);
    return result;
}

void Supply::persist(const ProxyRecord &record) { db.put("proxy:" + record.url, record.json()); }
void Supply::persistSource(const std::string &name) { db.put("source:" + name, feeds.at(name)); }

std::vector<ProxyView> Supply::views() const {
    const auto rules = policy();
    const auto at = epoch();
    std::vector<ProxyView> result;
    for (const auto &url : sortedUrls(records)) {
        const auto &record = records.at(url);
        auto verdict = classify(record, rules, at);
        const bool failing = record.failures > 0 || record.cooldownUntil > at || record.quarantined;
        result.push_back({url, record.protocol(), verdict.state, std::move(verdict.reason), record.checkedAt, failing,
                          record.failures > 0 || record.quarantined});
    }
    return result;
}

int Supply::usableCount() const {
    const auto rules = policy();
    const auto at = epoch();
    return int(std::count_if(records.begin(), records.end(), [&](const auto &entry) {
        return classify(entry.second, rules, at).state == ProxyState::Usable;
    }));
}

bool Supply::hasSources() const {
    return std::any_of(feeds.begin(), feeds.end(),
                       [](const auto &feed) { return feed.second.value("enabled", true); });
}

bool Supply::hasCandidates() const {
    if (!checking.empty() || !fetching.empty())
        return true;
    const auto rules = policy();
    const auto at = epoch();
    return std::any_of(records.begin(), records.end(), [&](const auto &entry) {
        const auto state = classify(entry.second, rules, at).state;
        return state == ProxyState::Unchecked || state == ProxyState::Stale || entry.second.due;
    });
}

void Supply::trafficFailure(const std::string &url, int threshold, Tick cooldownMs) {
    auto it = records.find(url);
    if (it == records.end())
        return;
    applyTrafficFailure(it->second, threshold, cooldownMs, epoch());
    persist(it->second);
    hooks.changed();
}

void Supply::trafficSuccess(const std::string &url) {
    auto it = records.find(url);
    if (it == records.end() || !it->second.trafficFailures)
        return;
    applyTrafficSuccess(it->second);
    persist(it->second);
}

void Supply::retryNow() { searchNow(); }

void Supply::recheck(const std::string &url) {
    if (const auto it = records.find(url); it != records.end() && !checking.contains(url))
        it->second.due = true;
}

void Supply::suspectAll(Tick quietMs) {
    const auto rules = policy();
    const auto at = epoch();
    for (auto &[_, record] : records)
        if (!record.blocked && admitted(record, rules) && record.verifiedAt && at - record.checkedAt >= quietMs) {
            record.due = true;
            persist(record);
        }
}

void Supply::pulse() {
    if (!*alive || !checkWorkers)
        return;
    while (!checkedRecently.empty() && checkedRecently.front() <= now() - minuteMs)
        checkedRecently.pop_front();
    fetchDue();
    checkDue();
}

J Supply::snapshot() const {
    const auto rules = policy();
    const auto at = epoch();
    J byState = J::object(), byProtocol = J::object(), bySource = J::object(), usableByProtocol = J::object();
    int usable = 0;
    auto count = [](J &table, const std::string &key) { table[key] = table.value(key, 0) + 1; };
    for (const auto &[url, record] : records) {
        const auto state = classify(record, rules, at).state;
        if (state == ProxyState::Usable) {
            ++usable;
            count(usableByProtocol, record.protocol());
        }
        count(byState, stateName(state));
        count(byProtocol, record.protocol());
        for (const auto &name : record.sources)
            count(bySource, name);
    }
    const int demand = need ? need + config.reserve : 0;
    return {{"total", records.size()},
            {"usable", usable},
            {"demand", demand},
            {"reserve", config.reserve},
            {"deficit", std::max(0, demand - usable)},
            {"checking", checking.size()},
            {"byState", byState},
            {"byProtocol", byProtocol},
            {"usableByProtocol", usableByProtocol},
            {"bySource", bySource},
            {"rates", {{"checkedPerMinute", checkedRecently.size()}}}};
}
} // namespace anydrip
