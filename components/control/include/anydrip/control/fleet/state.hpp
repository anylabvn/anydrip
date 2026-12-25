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

// A provider the app created to satisfy a fleet. Identity is fixed for its lifetime.
struct Member {
    std::string id, name, clientId, machineId;
    std::string resource, prefix; // 9Router names that prove ownership
    int index = 0;
    bool retiring = false;
    bool standby = false;       // a successor being provisioned, not yet in the combo
    bool verified = false;      // the AI service answered through this proxy and identity
    std::string replaces;       // id of the member this one took over from
    std::string failure;        // why it is broken: proxy | errors | resource; empty when fine
    Tick createdAt = 0;
    std::string proxy, nodeId, connectionId;
    std::string avoid;          // proxy not to bind again right away
    MemberHealth health;
    // Recomputed on every pass, never stored.
    bool recheck = false;      // waiting for a fresh probe of its proxy
    bool upstreamDown = false; // its errors are not its own fault: wait
    // It has been visible to 9Router or served traffic: identity and proxy are one unit now.
    bool established() const { return !standby && (!nodeId.empty() || health.requests); }
    bool active() const { return !retiring && !standby; }
    J json() const;
    static Member from(const J &stored);
};

struct FleetState {
    Fleet fleet;
    std::vector<Member> members;
    bool removing = false;
    int revision = 0; // bumps on every user change; invalidates leases and warm tunnels
    J replacements = J::array(); // [{at,oldId,newId,reason}], newest last
    J attempts = J::array();     // times a successor could not be reached and was dropped
    Tick windowFrom = 0;         // a user retry restarts the hourly replacement allowance
    J json() const;
    static FleetState from(const J &stored);
    int activeMembers() const;
};

// A new member with its own new identity.
Member newMember(int index);
// Adds or retires members until the fleet matches its count. Others stay untouched.
bool syncMembers(FleetState &state);
} // namespace anydrip
