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
    int failures = 0, wins = 0, trafficFailures = 0, passed = 0, total = 0, ms = 0;
    std::string error;

    int quality() const { return total ? 100 * passed / total : 0; }
    std::string protocol() const { return url.substr(0, url.find(':')); }
    J json() const;
    // Accepts the current shape and the previous trusted/approved/status shape.
    static ProxyRecord from(std::string url, const J &stored);
};

struct ProxyPolicy {
    Admission admission = Admission::TrustedSources;
    std::set<std::string> trustedSources, protocols;
    Tick freshMs = 0;
    int quarantineAfter = 1, recoveryWins = 1;
};

struct ProxyCheck {
    bool ok = false;
    bool refused = false; // the probe service refused us: no evidence about the proxy
    std::string error;
    int ms = 0;
};

struct ProxyVerdict {
    ProxyState state;
    std::string reason; // Vietnamese, one sentence
};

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
void applyTrafficSuccess(ProxyRecord &record);
void allowProxy(ProxyRecord &record);
void blockProxy(ProxyRecord &record);
} // namespace anydrip
