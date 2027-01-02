#include "anydrip/proxy/supply.hpp"
#include "anydrip/network/opencode_tls.hpp"
#include "anydrip/network/transport.hpp"

namespace anydrip {
namespace {
constexpr long probeNoContent = 204;               // probe contract: empty success
constexpr Tick scanWindowMs = 3000;                // window over which the scan rate is judged
constexpr std::string_view probeBody = "anydrip-ok"; // probe contract: success body

// What the AI service's refusal actually says. A free-tier 429 is one status for two different
// things (the exit spent its daily quota, or the request failed the client-shape gate), and a 403
// is either the network-level abuse block or a shape refusal, so the body decides the reaction.
enum class Refusal { None, Quota, Throttle, ShapeGate, NetworkAbuse };

Refusal classifyRefusal(const Result &response, bool keyed) {
    const auto body = lower(response.data);
    if (response.status == 429) {
        // FreeUsageLimitError is the free tier's daily quota (its message mentions OpenCode too);
        // a generic RateLimitError is a throttle and says nothing about the day's quota.
        if (body.find("freeusagelimiterror") != std::string::npos ||
            body.find("free usage limit") != std::string::npos)
            return Refusal::Quota;
        return Refusal::Throttle;
    }
    if (response.status != 403 || keyed)
        return Refusal::None;
    if (body.find("from within opencode") != std::string::npos)
        return Refusal::ShapeGate; // the request, not this exit, was refused
    return Refusal::NetworkAbuse; // "abusive traffic from this IP", abuse traffic detected, ...
}

// The echo endpoint answers with the caller's public address as plain text. Anything that is not
// one address (an error page, a JSON blob) is ignored rather than guessed at.
std::string parseExitIp(const std::string &data, bool &valid) {
    const auto text = trim(data);
    valid = false;
    if (text.empty() || text.size() > 45)
        return {};
    for (const char c : text)
        if (!std::isxdigit(static_cast<unsigned char>(c)) && c != '.' && c != ':')
            return {};
    valid = text.find('.') != std::string::npos || text.find(':') != std::string::npos;
    return valid ? text : std::string();
}

ProxyCheck runProbe(const std::string &probe, const std::string &exitUrl, const std::string &proxy,
                    int timeoutMs, const ProviderProbe &provider) {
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
        if (!exitUrl.empty()) {
            // The public address this exit shows the world, before any provider request: two
            // proxies behind one exit share a single quota bucket.
            const Result echo = fetch(exitUrl, std::min(timeoutMs, 4000), proxy);
            if (echo.error.empty() && echo.status >= 200 && echo.status < 300) {
                bool valid = false;
                const auto address = parseExitIp(echo.data, valid);
                if (valid)
                    check.exitIp = address;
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
        switch (classifyRefusal(response, provider.keyed)) {
        case Refusal::Quota:
            // The exit spent its daily free quota; the proxy itself works.
            check.rateLimited = true;
            check.cooldownMs = retryAfter; // jittered by the service: only a floor, not the reset
            check.error = "rate_limited";
            return check;
        case Refusal::Throttle:
            // A generic throttle: cool the proxy for the wait it was given, no quota verdict.
            check.rateLimited = true;
            check.cooldownMs = std::max(provider.rateLimitWaitMs, retryAfter);
            check.error = "rate_limited";
            return check;
        case Refusal::NetworkAbuse:
            // The network-level abuse block: this exit cannot be used, and it does not heal with
            // the next quota day, so it gets the long quarantine instead of the quota wait.
            check.networkBlocked = true;
            check.error = "network_blocked";
            return check;
        case Refusal::ShapeGate:
            // Our own request shape was refused: no evidence about this proxy either way.
            check.refused = true;
            check.error = "shape_gate";
            return check;
        case Refusal::None:
            break;
        }
        check.refused = response.status == 401 || response.status == 403;
        if (check.error.empty() && (response.status < 200 || response.status >= 300))
            check.error = "http_" + std::to_string(response.status);
        check.ok = check.error.empty();
        check.quota = check.ok;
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

void Supply::startCheck(const ProxyRecord &record, bool provider) {
    checking.insert(record.url);
    const bool spendProvider = provider && config.checkProvider && providerProbe.active();
    if (spendProvider)
        confirming.insert(record.url);
    asio::post(*checkWorkers, [this, url = record.url, addedAt = record.addedAt, probe = config.probeUrl,
                               exitUrl = config.exitIpUrl,
                               providerProbe = spendProvider ? this->providerProbe : ProviderProbe{},
                               timeout = config.probeTimeoutMs, flag = alive, post = hooks.post] {
        if (!*flag)
            return;
        ProxyCheck check;
        try {
            check = runProbe(probe, exitUrl, url, timeout, providerProbe);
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
void Supply::noteScanRate() {
    const Tick at = now();
    if (!scanWindowAt) {
        scanWindowAt = at;
        scanWindowDone = 0;
    }
    ++scanWindowDone;
    const Tick elapsed = at - scanWindowAt;
    if (elapsed < scanWindowMs)
        return;
    const double rate = double(scanWindowDone) * 1000.0 / double(elapsed);
    const int ceiling = std::max(1, config.checkConcurrency);
    const int floorValue = std::clamp(config.checkConcurrencyMin, 1, ceiling);
    if (scanRate > 0 && rate < scanRate * 0.95)
        scanConcurrency = std::max(floorValue, scanConcurrency * 3 / 4); // more threads bought less
    else if (scanConcurrency < ceiling)
        scanConcurrency = std::min(ceiling, scanConcurrency + std::max(1, scanConcurrency / 2));
    scanRate = rate;
    scanWindowAt = at;
    scanWindowDone = 0;
}

void Supply::checkDue() {
    if (!probeConfigured() || int(checking.size()) >= scanConcurrency)
        return;
    const auto steady = now();
    const bool scanned = scanDirty || steady >= nextScanAt;
    bool keepReady = false;
    if (scanned) {
        scanDirty = false;
        const auto &rules = policy();
        const auto at = epoch();
        int usable = 0, quotaConfirmed = 0;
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
                quotaConfirmed += record.quotaAt > 0;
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
        quotaConfirmedCache = quotaConfirmed;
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
    // A provider request spends one unit of that IP's daily free quota, so only the proxies the
    // pool will actually put to work (need + reserve) are confirmed with it: everything else is
    // checked with the free reach probe, and a bound member's first real request is the proof.
    int confirmLeft = config.checkProvider && providerProbe.active()
                          ? std::max(0, demand - quotaConfirmedCache - int(confirming.size()))
                          : 0;
    auto confirm = [&](const ProxyRecord &record) {
        if (record.due)
            return true; // a recheck someone asked for always asks the service itself
        if (confirmLeft <= 0 || record.quotaAt)
            return false;
        --confirmLeft;
        return true;
    };
    bool startedKeep = false;
    if (keepPos < keepQueue.size()) {
        const auto &rules = policy();
        const auto at = epoch();
        while (int(checking.size()) < scanConcurrency && keepPos < keepQueue.size()) {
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
            startCheck(record, confirm(record));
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
    while (int(checking.size()) < scanConcurrency && sparePos < spareQueue.size()) {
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
        startCheck(it->second, confirm(it->second));
    }
    if (checking.empty() && fetching.empty())
        searchFellShort();
    if (!keepReady && !startedKeep && pausedUntil > steady)
        nextScanAt = std::max(nextScanAt, pausedUntil);
}

void Supply::checkFinished(const std::string &url, Tick addedAt, const ProxyCheck &check) {
    checking.erase(url);
    confirming.erase(url);
    noteScanRate();
    auto it = records.find(url);
    const bool cacheValid = !usableDirty;
    // Removed (and possibly added again) while the probe was running.
    if (it != records.end() && it->second.addedAt == addedAt) {
        const auto &rules = policy();
        const auto at = epoch();
        const auto before = classify(it->second, rules, at).state;
        const bool hadQuota = it->second.quotaAt > 0;
        applyCheck(it->second, check, rules, at);
        checkedRecently.push_back(now());
        persistLater(it->second);
        const auto after = classify(it->second, rules, at).state;
        if (cacheValid) {
            if (before == ProxyState::Usable && after != ProxyState::Usable)
                --usableCache;
            if (before != ProxyState::Usable && after == ProxyState::Usable)
                ++usableCache;
            if (hadQuota != (it->second.quotaAt > 0))
                quotaConfirmedCache += it->second.quotaAt > 0 ? 1 : -1;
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
