#pragma once
#include "anydrip/core/base.hpp"

// Pure per-proxy state machine. No I/O: the supply executor feeds it observations.
namespace anydrip {
enum class Admission { Manual, TrustedSources, AnyPassing };

enum class ProxyState {
    Blocked,    // user block, wins over everything
    Excluded,   // protocol not enabled
    Unadmitted, // admission policy has not accepted it
    Cooling,    // live traffic proved it broken, waiting before a recheck
    Quarantine, // too many failed checks in a row
    Unchecked,  // never checked
    Failed,     // checked, never passed since the last failure
    Suspect,    // passed before, latest check failed
    Stale,      // passed, but the proof is too old
    Usable
};

struct ProxyRecord {
    std::string url;
    std::vector<std::string> sources;
    bool allowed = false, blocked = false, quarantined = false, due = false;
    Tick checkedAt = 0, verifiedAt = 0, cooldownUntil = 0, addedAt = 0;
    Tick quotaAt = 0; // last check that passed through the AI service itself: its quota was proven
    std::string exitIp; // public address the proxy exits from, as the exit-IP check last saw it
    // Times a probe went out after the quota wait and the service still answered "limit reached":
    // the reset was pushed back, so the exit is flagged instead of being retried every day.
    int resetAttempts = 0;
    int failures = 0, wins = 0, trafficFailures = 0, passed = 0, total = 0, ms = 0, avgMs = 0;
    std::string error;

    int quality() const { return total ? 100 * passed / total : 0; }
    // Smoothed probe latency: one lucky fast probe must not outrank a steady proxy.
    int latency() const { return avgMs > 0 ? avgMs : ms; }
    std::string_view protocolView() const { return std::string_view(url).substr(0, url.find(':')); }
    std::string protocol() const { return std::string(protocolView()); }
    J json() const;
    // Accepts the current shape and the previous trusted/approved/status shape.
    static ProxyRecord from(std::string url, const J &stored);
};

struct ProxyPolicy {
    Admission admission = Admission::TrustedSources;
    std::set<std::string> trustedSources;
    std::set<std::string, std::less<>> protocols; // transparent: classify looks up a string_view
    Tick freshMs = 0;
    int quarantineAfter = 1, recoveryWins = 1;
    // The free tier refills at UTC midnight, so a quota wait that only trusted Retry-After would come
    // back too early; the network-level abuse block has no published expiry at all, so it gets its
    // own, much longer wait, and an exit that answered the re-probe after its wait with the same
    // refusal twice is treated as permanently flagged.
    Tick resetMarginMs = 0, blockCooldownMs = 0;
    int resetAttemptsToFlag = 2;
};

// Milliseconds from `at` to the next UTC midnight: the free-tier quota window is a fixed UTC day.
Tick msUntilUtcMidnight(Tick at);

struct ProxyCheck {
    bool ok = false;
    bool refused = false; // the probe service refused us: no evidence about the proxy
    std::string error;
    int ms = 0;
    bool rateLimited = false; // the provider refused this exit IP (429): cool it for the wait
    Tick cooldownMs = 0;
    bool networkBlocked = false; // provider 403: the exit network is flagged for abuse, not out of quota
    bool quota = false;          // the provider itself answered: this exit still has quota
    std::string exitIp;          // address the exit-IP echo returned through this proxy, if any
};

struct ProxyVerdict {
    ProxyState state;
    const char *reason; // Vietnamese, one sentence; a literal, never allocated per record
};

// A proxy is useful in more than one way at once, so its meaning is kept as tags instead of one
// word: alive (the cheap probe passed: it can carry traffic), quota (the AI service itself
// answered through it: the pool that serves coding agents), cooling (daily quota spent, with the
// moment it recovers) and blocked (network-level abuse block, a long quarantine).
struct ProxyTags {
    bool alive = false;
    bool quota = false;
    bool cooling = false;
    bool blocked = false;
    Tick recoverAt = 0; // epoch ms of the next check for cooling/blocked, 0 when none is known
};
ProxyTags tagsOf(const ProxyRecord &record, const ProxyPolicy &policy, Tick at);

bool admitted(const ProxyRecord &record, const ProxyPolicy &policy);
ProxyVerdict classify(const ProxyRecord &record, const ProxyPolicy &policy, Tick at);
const char *stateName(ProxyState state);
// Good enough to receive a new binding.
inline bool bindable(ProxyState state) { return state == ProxyState::Usable; }
// An existing binding stays: nothing has proven the proxy definitely bad.
inline bool retained(ProxyState state) {
    return state == ProxyState::Usable || state == ProxyState::Stale || state == ProxyState::Suspect;
}

void applyCheck(ProxyRecord &record, const ProxyCheck &check, const ProxyPolicy &policy, Tick at);
// A resolve, connect or tunnel failure seen on live traffic.
void applyTrafficFailure(ProxyRecord &record, int threshold, Tick cooldownMs, Tick at);
void applyTrafficSuccess(ProxyRecord &record, Tick at = 0);
void allowProxy(ProxyRecord &record);
void blockProxy(ProxyRecord &record);
} // namespace anydrip
