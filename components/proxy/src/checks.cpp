#include "anydrip/proxy/supply.hpp"
#include "anydrip/network/opencode_tls.hpp"
#include "anydrip/network/transport.hpp"

namespace anydrip {
namespace {
constexpr long probeNoContent = 204;               // probe contract: empty success
constexpr std::string_view probeBody = "anydrip-ok"; // probe contract: success body

ProxyCheck runProbe(const std::string &probe, const std::string &proxy, int timeoutMs,
                    const ProviderProbe &provider) {
    ProxyCheck check;
    if (provider.active()) {
        // A dead proxy fails the cheap connectivity probe first; only a live exit address is
        // worth a provider request, which is slower and may be rate-limited.
        if (!probe.empty()) {
            const int reachTimeout = std::min(timeoutMs, 4000);
            const Result reach = fetch(probe, reachTimeout, proxy);
            if (!reach.error.empty() || (reach.status != probeNoContent && trim(reach.data) != probeBody)) {
                check.ms = int(reach.ms);
                check.error = reach.error.empty() ? "probe_mismatch" : reach.error;
                check.ok = false;
                return check;
            }
        }
        auto headers = provider.headers;
        const bool rotate = provider.freshSession && opencodeFreshSession(headers);
        Result response = fetch(provider.url, timeoutMs, proxy, "POST", provider.body, false, headers);
        Tick elapsed = response.ms;
        Tick retryAfter = response.retryAfterMs;
        if (response.status == 429 && rotate) {
            // A 429 can be session-quota exhaustion rather than IP-quota exhaustion: one retry
            // with a new session id on the same exit tells the two apart.
            opencodeFreshSession(headers);
            response = fetch(provider.url, timeoutMs, proxy, "POST", provider.body, false, headers);
            elapsed += response.ms;
            retryAfter = std::max(retryAfter, response.retryAfterMs);
        }
        check.ms = int(elapsed);
        check.error = response.error;
        if (response.status == 429 || (response.status == 403 && !provider.keyed)) {
            // The AI service refused this exit IP: the proxy works but cannot serve the fleet now.
            check.rateLimited = true;
            check.cooldownMs = std::max(provider.rateLimitWaitMs, retryAfter);
            check.error = "rate_limited";
            return check;
        }
        check.refused = response.status == 401 || response.status == 403;
        if (check.error.empty() && (response.status < 200 || response.status >= 300))
            check.error = "http_" + std::to_string(response.status);
        check.ok = check.error.empty();
        return check;
    }
    const Result response = fetch(probe, timeoutMs, proxy);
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
    const bool provider = config.checkProvider && providerProbe.active();
    asio::post(*checkWorkers, [this, url = record.url, addedAt = record.addedAt, probe = config.probeUrl,
                               providerProbe = provider ? this->providerProbe : ProviderProbe{},
                               timeout = config.probeTimeoutMs, flag = alive, post = hooks.post] {
        if (!*flag)
            return;
        ProxyCheck check;
        try {
            check = runProbe(probe, url, timeout, providerProbe);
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
// A full scan builds the two candidate queues; completions drain them without rescanning the
// whole inventory, so a busy check pool does not turn every finished probe into an O(N) pass.
void Supply::checkDue() {
    if (!probeConfigured() || int(checking.size()) >= config.checkConcurrency)
        return;
    const auto steady = now();
    const bool scanned = scanDirty || steady >= nextScanAt;
    bool keepReady = false;
    if (scanned) {
        scanDirty = false;
        const auto &rules = policy();
        const auto at = epoch();
        int usable = 0;
        Tick next = steady + scanCapMs, usableNext = steady + scanCapMs;
        auto consider = [&](Tick when) {
            const Tick delta = when > at ? when - at : 0;
            next = std::min(next, steady + delta);
        };
        struct Pending {
            std::pair<int, Tick> priority;
            const ProxyRecord *record;
        };
        std::vector<Pending> keep, spare;
        for (const auto &[url, record] : records) {
            const auto state = classify(record, rules, at).state;
            if (state == ProxyState::Usable) {
                ++usable;
                const Tick expires = record.verifiedAt + rules.freshMs;
                if (expires > at)
                    usableNext = std::min(usableNext, steady + expires - at);
                consider(expires);
                if (need && config.recheckMs)
                    consider(record.checkedAt + config.recheckMs);
            }
            if (checking.contains(url) || state == ProxyState::Blocked || state == ProxyState::Excluded ||
                state == ProxyState::Unadmitted || state == ProxyState::Cooling) {
                if (state == ProxyState::Cooling)
                    consider(record.cooldownUntil);
                continue;
            }
            const Tick age = at - record.checkedAt;
            const Tick retryMs = config.recheckMs ? config.recheckMs : config.backoffMaxMs;
            const bool retry = age >= retryMs;
            if (record.due) {
                keep.push_back({{0, record.checkedAt}, &record});
                keepReady = true;
            } else if (need && config.recheckMs && age >= config.recheckMs &&
                       (state == ProxyState::Usable || state == ProxyState::Stale ||
                        state == ProxyState::Suspect)) {
                keep.push_back({{1, record.checkedAt}, &record});
                keepReady = true;
            } else if (state == ProxyState::Unchecked && (!record.checkedAt || age >= config.backoffMs)) {
                spare.push_back({{2, record.addedAt}, &record});
            } else if (state == ProxyState::Stale && !config.recheckMs) {
                spare.push_back({{3, record.checkedAt}, &record});
            } else if (retry && (state == ProxyState::Failed || state == ProxyState::Quarantine ||
                                 state == ProxyState::Suspect)) {
                spare.push_back({{4, record.checkedAt}, &record});
            } else if (state == ProxyState::Unchecked) {
                consider(record.checkedAt + config.backoffMs);
            } else if (state == ProxyState::Failed || state == ProxyState::Quarantine ||
                       state == ProxyState::Suspect) {
                consider(record.checkedAt + retryMs);
            } else if (state == ProxyState::Stale && need && config.recheckMs) {
                consider(record.checkedAt + config.recheckMs);
            }
        }
        usableCache = usable;
        usableUntil = usableNext;
        usableDirty = false;
        nextScanAt = next;
        auto byPriority = [](const Pending &a, const Pending &b) { return a.priority < b.priority; };
        std::sort(keep.begin(), keep.end(), byPriority);
        std::sort(spare.begin(), spare.end(), byPriority);
        keepQueue.clear();
        keepPos = 0;
        keepQueue.reserve(keep.size());
        for (const auto &row : keep)
            keepQueue.push_back({row.record->url, row.record->checkedAt, row.priority.first});
        spareQueue.clear();
        sparePos = 0;
        spareQueue.reserve(spare.size());
        for (const auto &row : spare)
            spareQueue.push_back({row.record->url, row.record->checkedAt, row.priority.first});
    }
    const int demand = need ? need + config.reserve : 0;
    const bool enough = usableCache >= demand;
    bool startedKeep = false;
    if (keepPos < keepQueue.size()) {
        const auto &rules = policy();
        const auto at = epoch();
        while (int(checking.size()) < config.checkConcurrency && keepPos < keepQueue.size()) {
            const auto &pending = keepQueue[keepPos++];
            const auto it = records.find(pending.url);
            if (it == records.end() || checking.contains(pending.url) || it->second.checkedAt != pending.checkedAt)
                continue;
            const auto &record = it->second;
            const auto state = classify(record, rules, at).state;
            if (state == ProxyState::Blocked || state == ProxyState::Excluded ||
                state == ProxyState::Unadmitted || state == ProxyState::Cooling)
                continue;
            const Tick age = at - record.checkedAt;
            const bool recheck = need && config.recheckMs && age >= config.recheckMs &&
                                 (state == ProxyState::Usable || state == ProxyState::Stale ||
                                  state == ProxyState::Suspect);
            if (!record.due && !recheck)
                continue;
            startCheck(record);
            startedKeep = true;
        }
    }
    if (enough) {
        searchNow();
        return;
    }
    if (now() < pausedUntil) {
        if (!keepReady && !startedKeep)
            nextScanAt = std::max(nextScanAt, pausedUntil);
        return;
    }
    while (int(checking.size()) < config.checkConcurrency && sparePos < spareQueue.size()) {
        if (roundStarted >= config.checkBatch) {
            // Unchecked candidates are not a shortage: keep draining them across batches instead
            // of rescanning the inventory to discover the same queue again.
            if (spareQueue[sparePos].kind != 2)
                break;
            roundStarted = 0;
        }
        const auto &pending = spareQueue[sparePos++];
        const auto it = records.find(pending.url);
        if (it == records.end() || checking.contains(pending.url) || it->second.checkedAt != pending.checkedAt ||
            it->second.due)
            continue;
        ++roundStarted;
        startCheck(it->second);
    }
    if (checking.empty() && fetching.empty())
        searchFellShort();
    if (!keepReady && !startedKeep && pausedUntil > steady)
        nextScanAt = std::max(nextScanAt, pausedUntil);
}

void Supply::checkFinished(const std::string &url, Tick addedAt, const ProxyCheck &check) {
    checking.erase(url);
    auto it = records.find(url);
    const bool cacheValid = !usableDirty;
    // Removed (and possibly added again) while the probe was running.
    if (it != records.end() && it->second.addedAt == addedAt) {
        const auto &rules = policy();
        const auto at = epoch();
        const auto before = classify(it->second, rules, at).state;
        applyCheck(it->second, check, rules, at);
        checkedRecently.push_back(now());
        persistLater(it->second);
        const auto after = classify(it->second, rules, at).state;
        if (cacheValid) {
            if (before == ProxyState::Usable && after != ProxyState::Usable)
                --usableCache;
            if (before != ProxyState::Usable && after == ProxyState::Usable)
                ++usableCache;
            const Tick steady = now();
            if (after == ProxyState::Usable) {
                const Tick expires = it->second.verifiedAt + rules.freshMs;
                if (expires > at) {
                    usableUntil = std::min(usableUntil, steady + expires - at);
                    nextScanAt = std::min(nextScanAt, steady + expires - at);
                }
            } else if (after == ProxyState::Cooling && it->second.cooldownUntil > at) {
                nextScanAt = std::min(nextScanAt, steady + it->second.cooldownUntil - at);
            }
        }
        if (before != after) {
            // Only a change in usability can move a binding or replacement; bulk scans of
            // unchecked/failed proxies must not wake the reconciler or flood the event log.
            if (before == ProxyState::Usable || after == ProxyState::Usable) {
                hooks.log("supply", "proxy_state", {{"proxy", url}, {"from", stateName(before)},
                                                    {"to", stateName(after)}, {"error", it->second.error},
                                                    {"level", after == ProxyState::Usable ? "info" : "warn"}});
                hooks.changed();
            }
        }
    }
    // A finished probe frees a slot: fill it now from the cached queues instead of waiting for
    // the next background tick or rescanning the whole inventory.
    viewsDirty = snapshotDirty = candidatesDirty = true;
    checkDue();
}
} // namespace anydrip
