#pragma once
#include "anydrip/control/fleet/model.hpp"

namespace anydrip {
struct MemberHealth {
    std::string circuit = "closed"; // closed | paused (until retry) | cooldown (until `until`)
    std::string cause;              // auth | rate_limit | provider_errors
    Tick until = 0, lastOkAt = 0, requests = 0, failures = 0;
    int consecutive = 0, lastStatus = 0;
    // Connection failures, timeouts and 5xx since the last success; cooldowns do not reset it.
    int streak = 0;
    Tick streakSince = 0;
    std::string lastError;

    // A refused identity or quota must never lead to another identity or proxy.
    bool frozen() const { return circuit == "paused" || cause == "rate_limit"; }
    J json() const;
    static MemberHealth from(const J &stored);
};

// A member the app created to satisfy a fleet: one proxy bound to one identity. Identity is fixed
// for its lifetime and it lives only in fleet state, never in 9Router.
struct Member {
    std::string id, name, clientId, machineId;
    int index = 0;
    bool retiring = false;
    bool standby = false;       // a successor being provisioned, not yet in rotation
    bool verified = false;      // the AI service answered through this proxy and identity
    std::string replaces;       // id of the member this one took over from
    std::string failure;        // why it is broken: proxy | errors | resource; empty when fine
    Tick createdAt = 0;
    std::string proxy;
    std::string avoid;          // proxy not to bind again right away
    MemberHealth health;
    // Recomputed on every pass, never stored.
    bool recheck = false;      // waiting for a fresh probe of its proxy
    bool upstreamDown = false; // its errors are not its own fault: wait
    // It has been proven through its own proxy or served traffic: identity and proxy are one unit now.
    bool established() const { return !standby && (verified || health.requests); }
    bool active() const { return !retiring && !standby; }
    J json() const;
    static Member from(const J &stored);
};

struct FleetState {
    Fleet fleet;
    std::vector<Member> members;
    std::string credential;      // relay credential 9Router presents to the fleet's bridge
    std::string nodeId, connectionId; // the fleet's single provider in 9Router
    std::string proxyPoolId;     // the fleet's proxy pool for a built-in provider
    bool removing = false;
    int revision = 0; // bumps on every user change; invalidates leases and warm tunnels
    J replacements = J::array(); // [{at,oldId,newId,reason}], newest last
    J attempts = J::array();     // times a successor could not be reached and was dropped
    J refusals = J::array();     // [{at,member,code}] refusals of successors, newest last
    Tick windowFrom = 0;         // a user retry restarts the hourly replacement allowance
    J json() const;
    static FleetState from(const J &stored);
    int activeMembers() const;
};

// A new member with its own new identity.
Member newMember(int index);
// A fresh relay credential for one fleet: 32 random bytes, base64url without padding.
std::string newRelayCredential();
// Adds or retires members until the fleet matches its count. Others stay untouched.
bool syncMembers(FleetState &state);
} // namespace anydrip
