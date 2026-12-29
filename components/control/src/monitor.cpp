#include "context.hpp"
#include "anydrip/core/metrics.hpp"
#include "anydrip/network/telemetry.hpp"

namespace anydrip {
namespace {
// Keeps the time a problem first appeared while it stays.
void stamp(ControlContext &c, J &problems) {
    std::map<std::string, Tick> current;
    for (auto &problem : problems) {
        const auto key = str(problem, "key");
        const auto known = c.problemSince.find(key);
        current[key] = known == c.problemSince.end() ? epoch() : known->second;
        problem["since"] = current[key];
        problem.erase("key");
    }
    c.problemSince = std::move(current);
}

J problems(ControlContext &c, const J &supply, const J &router) {
    J rows = c.reconciler->problems();
    auto add = [&](const char *key, const char *severity, const char *area, const std::string &message,
                   const std::string &action) {
        rows.push_back({{"key", key}, {"severity", severity}, {"area", area}, {"message", message},
                        {"action", action}});
    };
    if (!router.value("reachable", false))
        add("router", "error", "router", "Không kết nối được 9Router.", "Kiểm tra 9Router đang chạy.");
    else if (!router.value("authenticated", false))
        add("router_auth", "error", "router", "9Router yêu cầu đăng nhập quản trị.",
            "Đăng nhập 9Router trên trang hệ thống.");
    if (supply["deficit"].get<int>() > 0) {
        if (!c.supply->probeConfigured())
            add("check_url", "error", "supply", "Chưa có địa chỉ để kiểm tra proxy.",
                "Điền \"Địa chỉ dùng để thử proxy\" trong cài đặt proxy.");
        else if (!c.supply->hasSources() && !c.supply->hasCandidates())
            add("no_source", "warn", "supply", "Thiếu proxy và không có nguồn nào để tìm thêm.",
                "Thêm nguồn proxy hoặc dán danh sách proxy.");
    }
    const J migrated = c.db.get("fleetMigration").value("problems", J::array());
    for (const auto &entry : migrated)
        rows.push_back(entry);
    stamp(c, rows);
    return rows;
}
} // namespace

J monitorSnapshot(ControlContext &c, J gateway, J tunnel) {
    J result = std::move(gateway);
    const J supply = c.supply->snapshot();
    J router = result.value("router", J::object());
    router.update(c.watch->facts());
    router["url"] = c.opt.router; // the 9Router page the console links to
    J output = result.value("output", J::object());
    output["tunnel"] = std::move(tunnel);
    output["selection"] = latencyJson(c.selectionLatency);
    // What client applications call right now, from the running options.
    const auto host = c.opt.listen == "0.0.0.0" ? std::string("127.0.0.1") : c.opt.listen;
    result["input"]["baseUrl"] = "http://" + host + ":" + std::to_string(c.opt.port) + "/v1";
    result["process"] = processUsage();
    result["router"] = router;
    result["output"] = std::move(output);
    result["supply"] = supply;
    result["fleets"] = c.reconciler->summaries();
    result["problems"] = problems(c, supply, router);
    return result;
}
} // namespace anydrip
