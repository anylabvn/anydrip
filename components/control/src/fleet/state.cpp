#include "anydrip/control/fleet/state.hpp"

namespace anydrip {
J MemberHealth::json() const {
    return {{"circuit", circuit},   {"cause", cause},           {"until", until},
            {"lastOkAt", lastOkAt}, {"requests", requests},     {"failures", failures},
            {"consecutive", consecutive}, {"lastStatus", lastStatus}, {"lastError", lastError},
            {"streak", streak}, {"streakSince", streakSince}};
}

MemberHealth MemberHealth::from(const J &stored) {
    MemberHealth h;
    h.circuit = str(stored, "circuit", "closed");
    h.cause = str(stored, "cause");
    h.until = stored.value("until", Tick(0));
    h.lastOkAt = stored.value("lastOkAt", Tick(0));
    h.requests = stored.value("requests", Tick(0));
    h.failures = stored.value("failures", Tick(0));
    h.consecutive = stored.value("consecutive", 0);
    h.lastStatus = stored.value("lastStatus", 0);
    h.lastError = str(stored, "lastError");
    h.streak = stored.value("streak", 0);
    h.streakSince = stored.value("streakSince", Tick(0));
    return h;
}

J Member::json() const {
    return {{"id", id},         {"name", name},     {"clientId", clientId}, {"machineId", machineId},
            {"index", index},   {"retiring", retiring}, {"proxy", proxy},
            {"standby", standby}, {"verified", verified}, {"replaces", replaces}, {"failure", failure},
            {"createdAt", createdAt}, {"avoid", avoid}, {"health", health.json()}};
}

Member Member::from(const J &stored) {
    Member m;
    m.id = str(stored, "id");
    m.name = str(stored, "name");
    m.clientId = str(stored, "clientId");
    m.machineId = str(stored, "machineId");
    m.index = stored.value("index", 0);
    m.retiring = stored.value("retiring", false);
    m.proxy = str(stored, "proxy");
    m.standby = stored.value("standby", false);
    m.verified = stored.value("verified", false);
    m.replaces = str(stored, "replaces");
    m.failure = str(stored, "failure");
    m.createdAt = stored.value("createdAt", Tick(0));
    m.avoid = str(stored, "avoid");
    m.health = MemberHealth::from(stored.value("health", J::object()));
    return m;
}

J FleetState::json() const {
    J list = J::array();
    for (const auto &member : members)
        list.push_back(member.json());
    return {{"fleet", fleet.json()}, {"members", list}, {"credential", credential},
            {"nodeId", nodeId}, {"connectionId", connectionId}, {"proxyPoolId", proxyPoolId},
            {"removing", removing}, {"revision", revision},
            {"replacements", replacements}, {"attempts", attempts}, {"refusals", refusals},
            {"windowFrom", windowFrom}};
}

FleetState FleetState::from(const J &stored) {
    FleetState s;
    const J &f = stored.at("fleet");
    // Already validated when saved; bounds that changed since must not drop stored data.
    FleetDefaults lenient;
    lenient.maxMembers = f.value("count", 1);
    s.fleet = parseFleet(f, lenient);
    for (const auto &member : stored.value("members", J::array()))
        s.members.push_back(Member::from(member));
    s.credential = str(stored, "credential");
    s.nodeId = str(stored, "nodeId");
    s.connectionId = str(stored, "connectionId");
    s.proxyPoolId = str(stored, "proxyPoolId");
    s.removing = stored.value("removing", false);
    s.revision = stored.value("revision", 0);
    s.replacements = stored.value("replacements", J::array());
    s.attempts = stored.value("attempts", J::array());
    s.refusals = stored.value("refusals", J::array());
    s.windowFrom = stored.value("windowFrom", Tick(0));
    return s;
}

int FleetState::activeMembers() const {
    return int(std::count_if(members.begin(), members.end(), [](const Member &m) { return m.active(); }));
}

Member newMember(int index) {
    Member m;
    m.id = uid();
    m.index = index;
    m.clientId = uid();
    m.machineId = uid();
    m.createdAt = epoch();
    return m;
}

std::string newRelayCredential() {
    constexpr std::size_t bytes = 32; // 256-bit credential 9Router presents to the bridge
    constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::random_device random; // platform entropy, never an expanded PRNG seed
    std::string out;
    out.reserve(43);
    unsigned buffer = 0;
    int bits = 0;
    for (std::size_t i = 0; i < bytes; ++i) {
        buffer = (buffer << 8) | (random() & 0xff);
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out.push_back(alphabet[(buffer >> bits) & 0x3f]);
        }
    }
    if (bits > 0)
        out.push_back(alphabet[(buffer << (6 - bits)) & 0x3f]);
    return out;
}

bool syncMembers(FleetState &state) {
    bool changed = false;
    const int wanted = state.removing ? 0 : state.fleet.count;
    std::set<int> used;
    for (const auto &member : state.members)
        if (!member.retiring)
            used.insert(member.index);
    for (int index = 1; state.activeMembers() < wanted; ++index) {
        if (used.contains(index))
            continue;
        state.members.push_back(newMember(index));
        changed = true;
    }
    std::stable_sort(state.members.begin(), state.members.end(),
                     [](const Member &a, const Member &b) { return a.index < b.index; });
    auto retire = [&](Member &member) {
        member.retiring = true;
        member.standby = false;
        member.proxy.clear();
        changed = true;
    };
    int excess = state.activeMembers() - wanted;
    for (auto it = state.members.rbegin(); excess > 0 && it != state.members.rend(); ++it)
        if (it->active()) {
            retire(*it);
            --excess;
        }
    for (auto &member : state.members) {
        // A successor whose predecessor is gone has nothing left to replace.
        if (member.standby && std::none_of(state.members.begin(), state.members.end(), [&](const Member &old) {
                return old.id == member.replaces && old.active();
            }))
            retire(member);
        const auto name = state.fleet.name + " " + std::to_string(member.index);
        if (member.name != name) {
            member.name = name;
            changed = true;
        }
    }
    return changed;
}
} // namespace anydrip
