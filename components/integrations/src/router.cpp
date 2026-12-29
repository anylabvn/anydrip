#include "anydrip/integrations/router.hpp"
#include "anydrip/network/transport.hpp"

namespace anydrip {
namespace {
constexpr long firstSuccess = 200, firstFailure = 300;

std::string operationName(const std::string &method, const std::string &path) {
    return method + " " + path.substr(0, path.find_first_of("/?"));
}
} // namespace

J RouterClient::call(const std::string &method, const std::string &path, const J &body) const {
    const Result response = fetch(base + "/api/" + path, timeoutMs, "", method,
                                  body.is_null() ? "" : dump(body), true);
    const auto operation = operationName(method, path);
    const int status = int(response.status);
    if (!response.error.empty() && !status)
        throw RouterError(0, "Không kết nối được 9Router (" + operation + ").");
    if (status < firstSuccess || status >= firstFailure)
        throw RouterError(status, "9Router trả HTTP " + std::to_string(status) + " cho " + operation + ".");
    if (!response.error.empty())
        throw RouterError(0, "9Router ngắt kết nối giữa chừng (" + operation + ").");
    J parsed = parse(response.data);
    if (!parsed.is_object() || (parsed.contains("error") && !parsed["error"].is_null() && !parsed.contains("valid")))
        throw RouterError(status, "9Router từ chối thao tác " + operation + ".");
    return parsed;
}

RouterSnapshot observe(const RouterClient &router) {
    auto list = [&](const std::string &path, const char *field) {
        J response = router.call("GET", path);
        if (!response.contains(field) || !response[field].is_array())
            throw RouterError(200, "Phiên bản 9Router trả dữ liệu không tương thích (" + path + ").");
        return response[field];
    };
    RouterSnapshot seen;
    seen.nodes = list("provider-nodes", "nodes");
    seen.connections = list("providers", "connections");
    // Proxy pools and provider strategies are optional: older 9Router builds lack them.
    try {
        J pools = router.call("GET", "proxy-pools");
        if (pools.contains("proxyPools") && pools["proxyPools"].is_array())
            seen.proxyPools = std::move(pools["proxyPools"]);
    } catch (const RouterError &error) {
        if (error.status != 404)
            throw;
    }
    try {
        J settings = router.call("GET", "settings");
        if (settings.is_object())
            seen.settings = std::move(settings);
    } catch (const RouterError &error) {
        if (error.status != 404)
            throw;
    }
    return seen;
}
} // namespace anydrip
