#include "context.hpp"

// Turns previously stored provider profiles into fleets, keeping their identities and proxies.
// The old rows stay untouched; anything unclear is only reported.
namespace anydrip {
namespace {
constexpr auto marker = "fleetMigration";

struct Profile {
    J data;
    bool applied = false; // it exists in 9Router, not only as a saved draft
    int index = 0;        // number taken from the key variable, 0 when it has none
    std::string keyPattern;
};

J problem(const std::string &key, const std::string &message, const std::string &action) {
    return {{"key", "migration:" + key}, {"severity", "warn"}, {"area", "fleet"}, {"message", message},
            {"action", action}};
}

void splitKey(Profile &profile) {
    const auto key = str(profile.data, "keyEnv");
    const auto last = key.find_last_not_of("0123456789");
    profile.keyPattern = key;
    if (last == std::string::npos || last + 1 == key.size() || key[last] != '_')
        return;
    profile.index = number(key.substr(last + 1));
    if (profile.index > 0)
        profile.keyPattern = key.substr(0, last + 1) + "{n}";
    Fleet pattern;
    pattern.keyEnv = profile.keyPattern;
    if (profile.index > 0 && memberKeyEnv(pattern, profile.index) != key) {
        profile.index = 0; // leading zeros: keep the exact name
        profile.keyPattern = key;
    }
}

std::string groupKey(const Profile &profile) {
    const J &p = profile.data;
    J shared = J::object();
    for (auto key : {"kind", "apiType", "baseUrl", "models", "clientHeader", "machineHeader", "userAgent",
                     "recovery", "enabled"})
        shared[key] = p.value(key, J());
    shared["mode"] = str(p.value("proxy", J::object()), "mode");
    shared["keyEnv"] = profile.keyPattern;
    shared["applied"] = profile.applied;
    return dump(shared);
}

// The fleet name is also the model prefix in 9Router, so it must be a plain token.
std::string sanitizeName(std::string base) {
    std::string out;
    for (const char c : base) {
        const bool ok = std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.';
        const char next = ok ? c : '-';
        if (next == '-' && (out.empty() || out.back() == '-'))
            continue;
        out.push_back(next);
    }
    while (!out.empty() && out.back() == '-')
        out.pop_back();
    if (out.empty())
        out = "fleet";
    if (out.size() > 100)
        out.resize(100);
    return out;
}

std::string fleetName(const std::vector<Profile> &group, std::set<std::string> &used) {
    auto base = str(group.front().data, "name", "fleet");
    if (group.size() > 1) {
        const auto last = base.find_last_not_of("0123456789");
        if (last != std::string::npos && base[last] == ' ')
            base.erase(last);
    }
    base = sanitizeName(base);
    auto name = base;
    for (int n = 2; !used.insert(name).second; ++n)
        name = base + "-" + std::to_string(n);
    return name;
}

J fleetBody(const std::vector<Profile> &group, const std::string &name, int count) {
    const J &p = group.front().data;
    const J &recovery = p.value("recovery", J::object());
    J overrides = J::object();
    const std::map<std::string, std::string> renamed = {
        {"proxyFailures", "proxyFailures"},          {"proxyCooldownSec", "proxyPauseSec"},
        {"providerFailures", "replaceAfterFailures"}, {"providerCooldownSec", "providerPauseSec"},
        {"rateLimitCooldownSec", "rateLimitWaitSec"}};
    for (const auto &[before, after] : renamed)
        if (recovery.contains(before))
            overrides[after] = recovery[before];
    // Profiles that pinned their proxy kept it; the closest behaviour is to stop and ask.
    if (recovery.contains("rotateProxy") && !recovery.value("rotateProxy", true))
        overrides["onFailure"] = "stop";
    return {{"name", name},
            // A draft that was never applied must not start provisioning on its own.
            {"enabled", group.front().applied && p.value("enabled", true)},
            {"count", count},
            {"upstream", {{"kind", str(p, "kind", "openai-compatible")}, {"apiType", str(p, "apiType", "chat")},
                          {"baseUrl", str(p, "baseUrl")}, {"keyEnv", group.front().keyPattern},
                          {"models", p.value("models", J::array())}}},
            {"proxy", {{"mode", str(p.value("proxy", J::object()), "mode", "exclusive")}}},
            {"identity", {{"clientHeader", str(p, "clientHeader", "X-AnyDrip-Client-Id")},
                          {"machineHeader", str(p, "machineHeader", "X-AnyDrip-Machine-Id")},
                          {"userAgent", str(p, "userAgent")}}},
            {"recovery", overrides}};
}
} // namespace

void migrateProfiles(ControlContext &c) {
    const J stored = c.db.get("providerProfiles", nullptr);
    J problems = J::array();
    if (!c.db.get(marker, nullptr).is_null())
        return;
    const J slots = c.db.get("slots", J::array());
    if (slots.is_array() && !slots.empty())
        problems.push_back(problem("slots", "Các proxy pool anydrip/1, anydrip/2... trong 9Router không còn được dùng.",
                                   "Gỡ chúng khỏi provider rồi xoá trong trang 9Router."));
    const J state = stored.is_object() ? stored.value("routerState", J::object()) : J::object();
    const J journal = state.value("profiles", J::object());
    const J health = c.db.get("providerHealth").value("profiles", J::object());
    const J bindings = stored.is_object() ? stored.value("runtimeAssignments", J::object()) : J::object();

    std::map<std::string, Profile> profiles;
    if (stored.is_object()) {
        for (const auto &p : stored.value("profiles", J::array()))
            profiles[str(p, "id")] = {p, false, 0, {}};
        for (const auto &p : stored.value("runtimeProfiles", J::array()))
            profiles[str(p, "id")] = {p, true, 0, {}}; // what runs wins over an unapplied edit
    }
    std::map<std::string, std::vector<Profile>> groups;
    for (auto &[id, profile] : profiles) {
        splitKey(profile);
        groups[groupKey(profile)].push_back(profile);
    }
    std::set<std::string> names;
    for (auto &[_, group] : groups) {
        std::sort(group.begin(), group.end(), [](const Profile &a, const Profile &b) {
            return std::tuple(a.index, str(a.data, "name")) < std::tuple(b.index, str(b.data, "name"));
        });
        std::set<int> indices;
        for (const auto &profile : group)
            if (profile.index)
                indices.insert(profile.index);
        const bool numbered = indices.size() == group.size();
        const auto name = fleetName(group, names);
        try {
            FleetDefaults bounds = FleetDefaults::from(*c.settings);
            bounds.maxMembers = std::max(bounds.maxMembers, int(group.size()));
            FleetState fleet;
            fleet.fleet = parseFleet(fleetBody(group, name, int(group.size())), bounds);
            int next = 0;
            for (const auto &profile : group) {
                const auto id = str(profile.data, "id");
                Member m;
                m.id = id;
                m.index = numbered ? profile.index : ++next;
                m.clientId = str(profile.data, "clientId");
                m.machineId = str(profile.data, "machineId");
                m.proxy = str(bindings.value(id, J::object()), "url");
                if (str(health.value(id, J::object()), "state") == "paused")
                    m.health = MemberHealth::from({{"circuit", "paused"}, {"cause", "auth"}});
                if (m.id.empty() || m.clientId.empty() || m.machineId.empty())
                    throw std::invalid_argument("missing identity");
                fleet.members.push_back(std::move(m));
            }
            c.reconciler->adopt(std::move(fleet));
        } catch (const std::exception &) {
            std::string list;
            for (const auto &profile : group)
                list += (list.empty() ? "" : ", ") + str(profile.data, "name");
            problems.push_back(problem(str(group.front().data, "id"),
                                       "Hồ sơ cũ chưa chuyển được thành nhóm provider (vẫn được giữ lại): " + list + ".",
                                       "Tạo nhóm provider mới thay thế."));
        }
    }
    for (const auto &[id, _] : journal.items())
        problems.push_back(problem(id, "Provider anydrip/profile/" + id + " của bản cũ có thể còn trong 9Router.",
                                   "Gỡ provider cũ trong trang 9Router."));
    if (state.contains("combos") && state["combos"].is_object() && !state["combos"].empty())
        problems.push_back(problem("combos", "Nhóm mô hình ghép của bản cũ có thể còn trong 9Router.",
                                   "Kiểm tra và xoá nhóm ghép cũ trong trang 9Router."));
    c.db.put(marker, {{"done", true}, {"problems", problems}});
}
} // namespace anydrip
