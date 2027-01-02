#include "anydrip/proxy/state.hpp"

namespace anydrip {
namespace {
constexpr Tick dayMs = 86400000;
}
Tick msUntilUtcMidnight(Tick at) {
    const Tick left = dayMs - at % dayMs;
    return left == dayMs ? 0 : left;
}

J ProxyRecord::json() const {
    return {{"sources", sources},      {"allowed", allowed},          {"blocked", blocked},
            {"quarantined", quarantined}, {"due", due},               {"checkedAt", checkedAt},
            {"verifiedAt", verifiedAt},   {"cooldownUntil", cooldownUntil}, {"addedAt", addedAt},
            {"quotaAt", quotaAt},         {"resetAttempts", resetAttempts}, {"exitIp", exitIp},
            {"failures", failures},       {"wins", wins},             {"trafficFailures", trafficFailures},
            {"passed", passed},           {"total", total},           {"ms", ms},
            {"avgMs", avgMs},             {"error", error}};
}

ProxyRecord ProxyRecord::from(std::string url, const J &stored) {
    ProxyRecord r;
    r.url = std::move(url);
    if (!stored.is_object())
        return r;
    for (const auto &source : stored.value("sources", J::array()))
        if (source.is_string())
            r.sources.push_back(source.get<std::string>());
    r.due = stored.value("due", false);
    r.failures = stored.value("failures", 0);
    r.wins = stored.value("wins", 0);
    r.passed = stored.value("passed", 0);
    r.total = stored.value("total", 0);
    r.ms = stored.value("ms", 0);
    r.avgMs = stored.value("avgMs", r.ms);
    r.error = str(stored, "error");
    if (stored.contains("status")) {
        // Previous records: a disabled row was a user decision, trusted+approved an explicit allow.
        r.blocked = !stored.value("enabled", true);
        r.allowed = stored.value("trusted", false) && stored.value("approved", false);
        r.quarantined = str(stored, "status") == "quarantine";
        r.checkedAt = stored.value("checked", Tick(0));
        r.verifiedAt = stored.value("verified", Tick(0));
        return r;
    }
    r.allowed = stored.value("allowed", false);
    r.blocked = stored.value("blocked", false);
    r.quarantined = stored.value("quarantined", false);
    r.checkedAt = stored.value("checkedAt", Tick(0));
    r.verifiedAt = stored.value("verifiedAt", Tick(0));
    r.cooldownUntil = stored.value("cooldownUntil", Tick(0));
    r.addedAt = stored.value("addedAt", Tick(0));
    r.quotaAt = stored.value("quotaAt", Tick(0));
    r.resetAttempts = stored.value("resetAttempts", 0);
    r.exitIp = str(stored, "exitIp");
    r.trafficFailures = stored.value("trafficFailures", 0);
    return r;
}

bool admitted(const ProxyRecord &record, const ProxyPolicy &policy) {
    if (record.blocked)
        return false;
    if (record.allowed || policy.admission == Admission::AnyPassing)
        return true;
    if (policy.admission == Admission::Manual)
        return false;
    return std::any_of(record.sources.begin(), record.sources.end(),
                       [&](const std::string &name) { return policy.trustedSources.contains(name); });
}

const char *stateName(ProxyState state) {
    switch (state) {
    case ProxyState::Blocked: return "blocked";
    case ProxyState::Excluded: return "excluded";
    case ProxyState::Unadmitted: return "unadmitted";
    case ProxyState::Cooling: return "cooling";
    case ProxyState::Quarantine: return "quarantine";
    case ProxyState::Unchecked: return "unchecked";
    case ProxyState::Failed: return "failed";
    case ProxyState::Suspect: return "suspect";
    case ProxyState::Stale: return "stale";
    case ProxyState::Usable: return "usable";
    }
    return "unchecked";
}

ProxyVerdict classify(const ProxyRecord &r, const ProxyPolicy &policy, Tick at) {
    if (r.blocked)
        return {ProxyState::Blocked, "Người dùng đã chặn proxy này."};
    if (!policy.protocols.contains(std::string_view(r.url).substr(0, r.url.find(':'))))
        return {ProxyState::Excluded, "Giao thức của proxy đang bị tắt trong cài đặt."};
    if (!admitted(r, policy))
        return {ProxyState::Unadmitted, "Chính sách nhận proxy chưa chấp nhận proxy này."};
    if (r.cooldownUntil > at)
        return {ProxyState::Cooling, r.error == "network_blocked"
                                         ? "Dịch vụ AI đang chặn địa chỉ mạng của proxy này, chờ kiểm tra lại."
                                     : r.error == "rate_limited"
                                         ? "Hết lượt dùng miễn phí của địa chỉ IP này, chờ cửa sổ ngày sau."
                                         : "Lưu lượng thật báo lỗi kết nối, proxy đang chờ kiểm tra lại."};
    if (r.quarantined)
        return {ProxyState::Quarantine, "Kiểm tra lỗi liên tiếp nhiều lần."};
    if (!r.total && !r.verifiedAt)
        return {ProxyState::Unchecked, "Chưa được kiểm tra."};
    if (r.failures > 0)
        return r.verifiedAt ? ProxyVerdict{ProxyState::Suspect, "Lần kiểm tra gần nhất bị lỗi."}
                            : ProxyVerdict{ProxyState::Failed, "Chưa lần kiểm tra nào đạt."};
    if (!r.verifiedAt || at - r.verifiedAt >= policy.freshMs)
        return {ProxyState::Stale, "Kết quả kiểm tra đã cũ, đang chờ kiểm tra lại."};
    return {ProxyState::Usable, "Đã kiểm tra đạt."};
}

ProxyTags tagsOf(const ProxyRecord &r, const ProxyPolicy &policy, Tick at) {
    ProxyTags tags;
    const auto state = classify(r, policy, at).state;
    tags.alive = state == ProxyState::Usable || state == ProxyState::Stale;
    tags.quota = tags.alive && r.quotaAt > 0;
    if (state == ProxyState::Cooling) {
        tags.cooling = r.error == "rate_limited";
        tags.blocked = r.error == "network_blocked";
        tags.recoverAt = r.cooldownUntil;
    } else if (state == ProxyState::Quarantine) {
        tags.blocked = true;
        tags.recoverAt = r.cooldownUntil > at ? r.cooldownUntil : 0;
    }
    return tags;
}

void applyCheck(ProxyRecord &r, const ProxyCheck &check, const ProxyPolicy &policy, Tick at) {
    r.due = false;
    r.checkedAt = at;
    r.ms = check.ms;
    r.error = check.ok ? "" : check.error;
    if (!check.exitIp.empty() && check.exitIp != r.exitIp) {
        // Another exit address is another quota bucket, not a continuation of the old one.
        r.exitIp = check.exitIp;
        r.quotaAt = 0;
        r.resetAttempts = 0;
    }
    if (check.rateLimited || check.networkBlocked) {
        // The AI service refused this exit IP: the proxy works but cannot serve the fleet now.
        // A 429 is the daily free quota: the server's Retry-After is jittered and cannot be
        // trusted as the reset time, so the wait always reaches the next UTC midnight. A 403 is
        // the network-level abuse block, which does not come back with the next day: it gets its
        // own long wait, and an exit that answers the re-probe after a wait with the same refusal
        // twice is flagged for good instead of being retried every day.
        r.verifiedAt = 0;
        r.wins = 0;
        r.quotaAt = 0;
        const bool blocked = check.networkBlocked;
        r.error = blocked ? "network_blocked" : "rate_limited";
        Tick wait = check.cooldownMs;
        if (blocked) {
            wait = std::max(wait, policy.blockCooldownMs);
        } else {
            if (r.cooldownUntil && r.cooldownUntil <= at)
                ++r.resetAttempts; // the previous wait ended and the limit is still there
            wait = std::max(wait, msUntilUtcMidnight(at) + policy.resetMarginMs);
            if (r.resetAttempts >= policy.resetAttemptsToFlag) {
                r.quarantined = true;
                wait = std::max(wait, policy.blockCooldownMs);
            }
        }
        r.cooldownUntil = std::max(r.cooldownUntil, at + wait);
        r.due = r.cooldownUntil > at; // recheck as soon as the wait ends, not after recheckMs
        return;
    }
    if (check.refused)
        return;
    ++r.total;
    if (check.ok) {
        ++r.passed;
        ++r.wins;
        r.avgMs = r.avgMs > 0 ? (r.avgMs * 3 + check.ms + 2) / 4 : check.ms;
        r.failures = 0;
        r.resetAttempts = 0;
        r.verifiedAt = at;
        if (check.quota)
            r.quotaAt = at;
        if (r.quarantined && r.wins >= policy.recoveryWins)
            r.quarantined = false;
        return;
    }
    ++r.failures;
    r.wins = 0;
    r.quotaAt = 0;
    if (r.failures >= policy.quarantineAfter)
        r.quarantined = true;
}

void applyTrafficFailure(ProxyRecord &r, int threshold, Tick cooldownMs, Tick at) {
    r.due = true;
    if (++r.trafficFailures < threshold)
        return;
    r.trafficFailures = 0;
    r.cooldownUntil = std::max(r.cooldownUntil, at + cooldownMs);
    r.verifiedAt = 0; // the old proof no longer holds
    r.quotaAt = 0;    // live traffic went through it since the last proof
}

void applyTrafficSuccess(ProxyRecord &r, Tick at) {
    r.trafficFailures = 0;
    if (at) // a real request answered through this exit: it belongs to the quota pool now
        r.quotaAt = at;
}

void allowProxy(ProxyRecord &r) {
    r.allowed = true;
    r.blocked = false;
    r.quarantined = false;
    r.failures = 0;
    r.resetAttempts = 0;
    r.cooldownUntil = 0;
    r.due = true;
}

void blockProxy(ProxyRecord &r) {
    r.blocked = true;
    r.allowed = false;
    r.due = false;
}
} // namespace anydrip
