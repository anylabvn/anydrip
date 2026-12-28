#include "anydrip/integrations/router.hpp"

namespace anydrip {
namespace {
bool remoteId(const std::string &id) {
    constexpr std::size_t maxId = 120; // 9Router ids are short opaque tokens
    return !id.empty() && id.size() < maxId &&
           id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") ==
               std::string::npos;
}

J status(const RouterClient &router) {
    J result = {{"reachable", true}, {"authenticated", true}, {"version", nullptr}, {"routing", J::object()}};
    try {
        const J settings = router.call("GET", "settings");
        for (auto key : {"requestTimeout", "retryCount"})
            if (settings.contains(key))
                result["routing"][key] = settings[key];
    } catch (const RouterError &error) {
        result["reachable"] = error.status != 0;
        result["authenticated"] = false;
        result["error"] = error.what();
        return result;
    }
    try {
        const J version = router.call("GET", "version");
        result["version"] = version.contains("currentVersion") ? version["currentVersion"]
                                                               : version.value("version", J(nullptr));
    } catch (const RouterError &) {
        // Older releases have no version endpoint.
    }
    return result;
}
} // namespace

J routerView(const RouterClient &router, const J &query) {
    const auto action = str(query, "action", "status"), id = str(query, "id");
    if (action == "status")
        return status(router);
    if (action == "providers") {
        J nodes = router.call("GET", "provider-nodes"), connections = router.call("GET", "providers");
        clean(nodes);
        clean(connections);
        return {{"nodes", nodes.value("nodes", J::array())},
                {"connections", connections.value("connections", J::array())}};
    }
    if (action == "combos") {
        require(id.empty() || remoteId(id), "Mã nhóm mô hình không hợp lệ.");
        J combos = router.call("GET", id.empty() ? "combos" : "combos/" + id);
        clean(combos);
        if (!id.empty())
            return combos;
        return {{"combos", combos.value("combos", J::array())}};
    }
    require(action == "models", "Thao tác 9Router không được hỗ trợ.");
    require(id.empty() || remoteId(id), "Mã kết nối không hợp lệ.");
    // Model lists are upstream data, not configuration: passed through unchanged.
    return router.call("GET", id.empty() ? "models" : "providers/" + id + "/models");
}
} // namespace anydrip
