#include "anydrip/proxy/supply.hpp"
#include "anydrip/network/transport.hpp"

namespace anydrip {
namespace {
constexpr long probeNoContent = 204;               // probe contract: empty success
constexpr std::string_view probeBody = "anydrip-ok"; // probe contract: success body

ProxyCheck runProbe(const std::string &probe, const std::string &proxy, int timeoutMs) {
    const Result response = fetch(probe, timeoutMs, proxy);
    ProxyCheck check;
    check.ms = int(response.ms);
    check.error = response.error;
    check.refused = response.status == 401 || response.status == 403 || response.status == 429;
    if (check.error.empty() && response.status != probeNoContent && trim(response.data) != probeBody)
        check.error = "probe_mismatch";
    check.ok = check.error.empty();
    return check;
}
} // namespace

void Supply::startCheck(const ProxyRecord &record) {
    checking.insert(record.url);
    asio::post(*checkWorkers, [this, url = record.url, addedAt = record.addedAt, probe = config.probeUrl,
                               timeout = config.probeTimeoutMs, flag = alive, post = hooks.post] {
        if (!*flag)
            return;
        ProxyCheck check;
        try {
            check = runProbe(probe, url, timeout);
        } catch (...) {
            check.error = "probe_failed";
        }
        post([this, url, addedAt, check, flag] {
            if (*flag)
                checkFinished(url, addedAt, check);
        });
    });
}

// Order: user requests, then keeping admitted proxies fresh, then, only while short of
// demand, a bounded round of new and failed ones followed by a growing pause.
void Supply::checkDue() {
    if (config.probeUrl.empty())
        return;
    const auto rules = policy();
    const auto at = epoch();
    int usable = 0;
    std::vector<std::pair<std::pair<int, Tick>, const ProxyRecord *>> keep, spare;
    for (const auto &[url, record] : records) {
        const auto state = classify(record, rules, at).state;
        if (state == ProxyState::Usable)
            ++usable;
        if (checking.contains(url) || state == ProxyState::Blocked || state == ProxyState::Excluded ||
            state == ProxyState::Unadmitted || state == ProxyState::Cooling)
            continue;
        const Tick age = at - record.checkedAt;
        const bool retry = age >= (config.recheckMs ? config.recheckMs : config.backoffMaxMs);
        if (record.due)
            keep.push_back({{0, record.checkedAt}, &record});
        else if (need && config.recheckMs && age >= config.recheckMs &&
                 (state == ProxyState::Usable || state == ProxyState::Stale || state == ProxyState::Suspect))
            keep.push_back({{1, record.checkedAt}, &record});
        else if (state == ProxyState::Unchecked && (!record.checkedAt || age >= config.backoffMs))
            spare.push_back({{2, record.addedAt}, &record});
        else if (state == ProxyState::Stale && !config.recheckMs)
            spare.push_back({{3, record.checkedAt}, &record});
        else if (retry && (state == ProxyState::Failed || state == ProxyState::Quarantine))
            spare.push_back({{4, record.checkedAt}, &record});
    }
    auto byPriority = [](const auto &a, const auto &b) { return a.first < b.first; };
    std::sort(keep.begin(), keep.end(), byPriority);
    std::sort(spare.begin(), spare.end(), byPriority);
    for (const auto &[_, record] : keep) {
        if (int(checking.size()) >= config.checkConcurrency)
            return;
        startCheck(*record);
    }
    const int demand = need ? need + config.reserve : 0;
    if (usable >= demand) {
        searchNow();
        return;
    }
    if (now() < pausedUntil)
        return;
    for (const auto &[_, record] : spare) {
        if (int(checking.size()) >= config.checkConcurrency || roundStarted >= config.checkBatch)
            break;
        ++roundStarted;
        startCheck(*record);
    }
    if (checking.empty() && fetching.empty())
        searchFellShort();
}

void Supply::checkFinished(const std::string &url, Tick addedAt, const ProxyCheck &check) {
    checking.erase(url);
    auto it = records.find(url);
    // Removed (and possibly added again) while the probe was running.
    if (it == records.end() || it->second.addedAt != addedAt)
        return;
    const auto rules = policy();
    const auto before = classify(it->second, rules, epoch()).state;
    applyCheck(it->second, check, rules, epoch());
    checkedRecently.push_back(now());
    persist(it->second);
    const auto after = classify(it->second, rules, epoch()).state;
    if (before != after) {
        hooks.log("supply", "proxy_state", {{"proxy", url}, {"from", stateName(before)},
                                            {"to", stateName(after)}, {"error", it->second.error},
                                            {"level", after == ProxyState::Usable ? "info" : "warn"}});
        hooks.changed();
    }
}
} // namespace anydrip
