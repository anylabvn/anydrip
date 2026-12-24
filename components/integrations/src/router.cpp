#include "anydrip/integrations/router.hpp"

namespace anydrip {
J Router::request(std::string path, std::string method, J input) {
    Result res =
        fetch(base + "/api/" + path, 10000, "", method, input.is_null() ? "" : dump(input), true);
    if (!res.error.empty())
        throw std::invalid_argument("9Router " + res.error);
    J j = parse(res.data);
    require(j.is_object() && (!j.contains("error") || j["error"].is_null() || j.contains("valid")),
            "9Router unexpected response");
    return j;
}

J Router::manage(J cmd) {
    std::string resource = str(cmd, "resource"), verb = str(cmd, "method", "GET"), id = str(cmd, "id");
    static const std::map<std::string, std::set<std::string>> allow = {
        {"providers", {"GET", "POST", "PUT", "DELETE"}},
        {"provider-nodes", {"GET", "POST", "PUT", "DELETE"}},
        {"combos", {"GET", "POST", "PUT", "DELETE"}},
        {"models/alias", {"GET", "PUT", "DELETE"}},
        {"settings", {"GET", "PATCH"}},
        {"proxy-pools", {"GET"}},
        {"usage", {"GET"}},
        {"test", {"POST"}},
        {"models", {"GET"}}};
    require(allow.contains(resource) && allow.at(resource).contains(verb),
            "Unsupported router operation");
    require(id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") ==
                std::string::npos &&
            id.size() < 120);
    std::string path = resource;
    if (resource == "test" || resource == "models") {
        require(!id.empty());
        path = "providers/" + id + "/" + resource;
    } else if (resource == "models/alias" && verb == "DELETE") {
        require(!id.empty());
        path += "?alias=" + id;
    } else if (resource == "usage" || verb == "DELETE" ||
               (verb == "PUT" && resource != "models/alias")) {
        require(!id.empty());
        path += "/" + id;
    } else
        require(id.empty());
    J body = cmd.value("body", J::object());
    require(body.is_object());
    safeConfig(body);
    if (resource == "settings") {
        static const std::set<std::string> permitted = {"fallbackStrategy",
                                                        "comboStrategy",
                                                        "comboStrategies",
                                                        "providerStrategies",
                                                        "comboStickyRoundRobinLimit",
                                                        "stickyRoundRobinLimit",
                                                        "requestTimeout",
                                                        "retryCount"};
        if (verb == "GET") {
            J response = request("settings"), out = J::object();
            for (auto &k : permitted)
                if (response.contains(k))
                    out[k] = response[k];
            clean(out);
            return out;
        }
        for (auto &[k, _] : body.items())
            require(permitted.contains(k), "Unsupported setting");
        auto before = request("settings");
        for (auto k : {"providerStrategies", "comboStrategies"})
            if (body.contains(k)) {
                J merged = before.value(k, J::object());
                merged.merge_patch(body[k]);
                body[k] = merged;
            }
        request(path, verb, body);
        return J{{"updated", true}};
    }
    if (resource == "providers") {
        for (auto &[k, _] : body.items())
            require(std::set<std::string>{"provider", "name", "priority", "globalPriority", "isActive",
                                          "defaultModel", "proxyPoolId", "providerSpecificData",
                                          "keyEnv"}
                        .contains(k),
                    "Unsupported provider field");
        if (body.contains("keyEnv")) {
            std::string name = str(body, "keyEnv");
            require(name.starts_with("ANYDRIP_KEY_") && label(name) && !env(name.c_str()).empty(),
                    "Provider key unavailable");
            body.erase("keyEnv");
            body["apiKey"] = env(name.c_str());
        }
    }
    J res = request(path, verb, verb == "GET" || verb == "DELETE" ? J(nullptr) : body);
    clean(res);
    return res;
}

J Router::sync(J desired, bool apply) {
    J pools = request("proxy-pools?includeUsage=true");
    require(pools.contains("proxyPools") && pools["proxyPools"].is_array(), "No proxyPools API");
    J plan = J::array(), done = J::array();
    std::map<std::string, J> owned;
    for (auto &row : pools["proxyPools"]) {
        std::string name = str(row, "name");
        if (!name.starts_with("anydrip/") || number(name.substr(8)) < 1 ||
            name != "anydrip/" + std::to_string(number(name.substr(8))))
            continue;
        require(!owned.contains(name) && !str(row, "id").empty() &&
                    str(row, "id").find_first_not_of(
                        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") ==
                        std::string::npos,
                "Ambiguous managed slot");
        require(safeURL(str(row, "proxyUrl")) ||
                    (str(row, "proxyUrl").starts_with("socks") &&
                     str(row, "proxyUrl").find_first_of("@?#") == std::string::npos),
                "Unsafe existing slot");
        owned[name] = row;
    }
    auto change = [&](std::string name, J after) {
        J before = nullptr;
        std::string id;
        if (owned.contains(name)) {
            auto &row = owned[name];
            before = J::object();
            id = str(row, "id");
            for (auto k : {"name", "proxyUrl", "strictProxy", "isActive", "noProxy", "type"})
                if (row.contains(k))
                    before[k] = row[k];
            if (before == after)
                return;
        }
        plan.push_back({{"slot", name}, {"id", id}, {"before", before}, {"after", after}});
    };
    // Preserve slot IDs and provider bindings. Excess slots are disabled.
    int index = 0;
    for (auto &url : desired) {
        std::string name = "anydrip/" + std::to_string(++index);
        change(name, {{"name", name},
                      {"proxyUrl", url},
                      {"isActive", true},
                      {"strictProxy", true},
                      {"type", "http"},
                      {"noProxy", ""}});
    }
    for (auto &[name, row] : owned) {
        if (number(name.substr(8)) <= index || !row.value("isActive", false))
            continue;
        J disabled = J::object();
        for (auto k : {"name", "proxyUrl", "strictProxy", "isActive", "noProxy", "type"})
            if (row.contains(k))
                disabled[k] = row[k];
        disabled["isActive"] = false;
        change(name, disabled);
    }
    J result = {{"plan", plan}, {"applied", false}};
    if (apply)
        try {
            for (auto step : plan) {
                std::string id = str(step, "id");
                if (!id.empty()) {
                    auto current = request("proxy-pools/" + id).at("proxyPool");
                    auto snapshot = owned.at(str(step, "slot"));
                    snapshot.erase("boundConnectionCount");
                    require(current == snapshot, "Concurrent router edit");
                }
                auto out = request(id.empty() ? "proxy-pools" : "proxy-pools/" + id,
                                   id.empty() ? "POST" : "PUT", step["after"]);
                std::string saved = str(out.at("proxyPool"), "id");
                require(!saved.empty() && (id.empty() || id == saved), "Unknown write result");
                step["id"] = saved;
                done.push_back(step);
                auto actual = request("proxy-pools/" + saved).at("proxyPool");
                for (auto &[k, v] : step["after"].items())
                    require(actual.contains(k) && actual[k] == v, "Readback mismatch");
            }
            result["applied"] = true;
        } catch (...) {
            bool ok = true;
            for (auto i = done.rbegin(); i != done.rend(); ++i)
                try {
                    std::string path = "proxy-pools/" + str(*i, "id");
                    auto curr = request(path).at("proxyPool");
                    require(curr["proxyUrl"] == (*i)["after"]["proxyUrl"] &&
                            curr["name"] == (*i)["slot"]);
                    if ((*i)["before"].is_null())
                        request(path, "DELETE");
                    else
                        request(path, "PUT", (*i)["before"]);
                } catch (...) {
                    ok = false;
                }
            result["error"] = "Sync failed. Refresh to reconcile any uncertain write";
            result["rollback"] = ok ? "confirmed writes reverted" : "manual check required";
        }
    clean(result);
    return result;
}

} // namespace anydrip
