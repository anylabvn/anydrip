#include "anydrip/control/fleet/status.hpp"
#include "anydrip/control/fleet/binding.hpp"

namespace anydrip {
namespace {
constexpr int unauthorizedStatus = 401, forbiddenStatus = 403;

struct Reason {
    std::string code, message, action;
    bool needsUser = false;
    int rank = 0; // higher wins when members differ
};

struct MemberView {
    std::string state;
    Reason reason;
};

// The contract's short codes; several messages share one.
std::string shortCode(const std::string &code, const Member &member) {
    static const std::map<std::string, std::string> codes = {
        {"missing_key", "auth"},        {"auth_failed", "auth"},       {"rate_limited", "rate_limit"},
        {"provider_cooldown", "errors"}, {"service_down", "outage"},    {"replacement_limit", "limit"},
        {"no_check_url", "supply"},     {"proxy_not_allowed", "supply"}, {"no_source", "supply"},
        {"proxy_shortage", "supply"},   {"foreign_connection", "resource"}, {"removing", "provisioning"},
        {"verifying", "provisioning"},  {"no_models", "provisioning"}, {"provisioning", "provisioning"}};
    if (code == "replacing" || code == "member_stopped")
        return member.failure.empty() ? "provisioning" : member.failure;
    const auto found = codes.find(code);
    return found == codes.end() ? "" : found->second; // ready and paused have none
}

MemberView describe(const FleetState &fleetState, const Member &member, const StatusFacts &facts, Tick at) {
    const auto &fleet = fleetState.fleet;
    const auto &health = member.health;
    const auto key = memberKeyEnv(fleet, member.index);
    if (member.retiring)
        return {"removing",
                facts.foreign.contains(member.id)
                    ? Reason{"foreign_connection", "Có kết nối khác đang dùng provider này nên chưa xoá được.",
                             "Gỡ kết nối đó trong 9Router.", true, 3}
                    : Reason{"removing", "Đang gỡ khỏi 9Router.", "", false, 1}};
    if (!fleet.enabled)
        return {"paused", {"paused", "Nhóm provider đang tạm dừng.", "Bấm \"Chạy tiếp\".", true, 1}};
    if (!facts.keyPresent.contains(member.id))
        return {"no_key",
                {"missing_key", "Thiếu khoá API: biến môi trường " + key + " chưa được đặt.",
                 "Đặt biến " + key + " rồi khởi động lại AnyDrip.", true, 9}};
    if (health.circuit == "paused")
        return {"auth",
                {"auth_failed", "Dịch vụ AI từ chối khoá hoặc quyền (mã " + std::to_string(health.lastStatus) + ").",
                 "Kiểm tra khoá trong " + key + " rồi bấm \"Thử lại ngay\".", true, 8}};
    if (member.upstreamDown)
        return {"cooldown",
                {"service_down",
                 facts.probeConfigured || fleet.direct()
                     ? "Dịch vụ AI đang lỗi còn đường ra vẫn ổn, nên giữ nguyên provider và chờ."
                     : "Gọi dịch vụ AI bị lỗi; chưa kiểm tra được proxy nên giữ nguyên provider và chờ.",
                 "", false, 5}};
    if (health.circuit == "cooldown" && health.until > at)
        return {"cooldown",
                health.cause == "rate_limit"
                    ? Reason{"rate_limited", "Dịch vụ AI báo gửi quá nhanh, đang chờ hết thời gian.", "", false, 6}
                    : Reason{"provider_cooldown", "Provider lỗi liên tiếp, đang tạm nghỉ.", "", false, 5}};
    if (member.standby && facts.routable.contains(member.id))
        return {"standby", {"replacing", "Đang chuẩn bị và thử provider thay thế.", "", false, 2}};
    if (!member.failure.empty()) {
        if (successorOf(fleetState, member.id))
            return {"replacing", {"replacing", "Provider hỏng đang được thay bằng provider mới.", "", false, 4}};
        if (facts.recovery.onFailure == "stop")
            return {"broken",
                    {"member_stopped", "Provider bị hỏng và nhóm provider được đặt là dừng lại khi hỏng.",
                     "Kiểm tra nguyên nhân rồi bấm \"Thử lại ngay\".", true, 7}};
        if (!allowanceLeft(fleetState, facts.recovery, at) || attemptsExhausted(fleetState, facts.recovery, at))
            return {"broken",
                    {"replacement_limit", "Provider bị hỏng nhưng đã hết số lần thay mới trong giờ này.",
                     "Kiểm tra nguyên nhân rồi bấm \"Thử lại ngay\".", true, 7}};
    }
    if (!facts.routable.contains(member.id) || !member.failure.empty()) {
        if (!facts.probeConfigured)
            return {"no_proxy",
                    {"no_check_url", "Chưa có địa chỉ để kiểm tra proxy.",
                     "Điền \"Địa chỉ dùng để thử proxy\" trong cài đặt proxy.", true, 7}};
        if (facts.admission == Admission::Manual)
            return {"no_proxy",
                    {"proxy_not_allowed", "Chưa có proxy nào được bạn cho phép dùng.",
                     "Cho phép proxy trong danh sách proxy hoặc đổi chính sách nhận proxy.", true, 7}};
        if (!facts.hasSources && !facts.hasCandidates)
            return {"no_proxy",
                    {"no_source", "Không còn proxy để thử và chưa có nguồn proxy nào.",
                     "Thêm nguồn proxy hoặc dán danh sách proxy.", true, 7}};
        return {"no_proxy",
                {"proxy_shortage", "Chưa đủ proxy đạt kiểm tra, đang tìm thêm.",
                 facts.admission == Admission::TrustedSources
                     ? "Nếu chờ lâu, đánh dấu tin cậy cho nguồn hoặc thêm nguồn khác."
                     : "Nếu chờ lâu, thêm nguồn proxy khác.",
                 false, 4}};
    }
    if (fleet.models.empty())
        return {"provisioning",
                {"no_models", "Nhóm provider chưa chọn mô hình nên chưa vào combo.",
                 "Mở nhóm provider, tải danh sách mô hình rồi chọn ít nhất một.", true, 6}};
    if (!facts.provisioned.contains(member.id) && facts.foreign.contains(member.id))
        return {"provisioning",
                {"foreign_connection", "Có kết nối khác đang dùng cấu hình của provider này trong 9Router.",
                 "Gỡ kết nối đó trong 9Router.", true, 6}};
    if (!facts.provisioned.contains(member.id))
        return {"provisioning", {"provisioning", "Đang thiết lập trong 9Router.", "", false, 2}};
    if (!member.verified)
        return {"provisioning",
                {"verifying", "Đang thử kết nối tới dịch vụ AI qua proxy của provider.",
                 health.lastError.empty() ? "" : "Xem nhật ký của provider nếu chờ lâu.", false, 2}};
    return {"ready", {}};
}
} // namespace

J fleetStatus(const FleetState &state, const StatusFacts &facts, Tick at) {
    J members = J::array();
    Reason top;
    int ready = 0, desired = 0, waitingProxy = 0, blocked = 0;
    for (const auto &member : state.members) {
        const auto view = describe(state, member, facts, at);
        const auto &h = member.health;
        members.push_back({{"id", member.id},
                           {"name", member.name},
                           {"clientId", member.clientId},
                           {"machineId", member.machineId},
                           {"proxy", member.proxy},
                           {"state", view.state},
                           {"reason", view.reason.message},
                           {"action", view.reason.action},
                           {"reasonCode", shortCode(view.reason.code, member)},
                           // null: the user has to act; 0: being worked on, no fixed time
                           {"nextAttemptAt", view.reason.needsUser ? J(nullptr)
                                             : J(h.circuit == "cooldown" && h.until > at ? h.until : Tick(0))},
                           {"keyEnv", memberKeyEnv(state.fleet, member.index)},
                           {"connectionId", member.connectionId},
                           {"createdAt", member.createdAt},
                           {"replaces", member.replaces.empty() ? J(nullptr) : J(member.replaces)},
                           {"lastOkAt", h.lastOkAt},
                           {"requests", h.requests},
                           {"failures", h.failures},
                           {"p95Ms", nullptr}});
        if (view.reason.rank > top.rank)
            top = view.reason;
        if (!member.active())
            continue;
        ++desired;
        ready += view.state == "ready";
        waitingProxy += view.state == "no_proxy";
        blocked += view.reason.needsUser;
    }
    // A failing 9Router explains everything that is not ready yet.
    if (ready < desired && state.fleet.enabled) {
        if (facts.routerStatus == 0)
            top = {"router_unreachable", "Không kết nối được 9Router.", "Kiểm tra 9Router đang chạy.", true, 10};
        else if (facts.routerStatus == unauthorizedStatus || facts.routerStatus == forbiddenStatus)
            top = {"router_unauthorized", "9Router yêu cầu đăng nhập quản trị.", "Đăng nhập 9Router trên trang hệ thống.",
                   true, 10};
        else if (!facts.routerError.empty() && top.rank <= 2)
            top = {"router_rejected", facts.routerError, "Xem nhật ký khu vực 9Router.", false, 3};
    }
    std::string phase;
    if (!state.fleet.enabled)
        phase = "paused";
    else if (desired && ready == desired)
        phase = "ready";
    else if (ready)
        phase = "degraded";
    else if (desired && (blocked == desired || top.rank >= 10))
        phase = "blocked";
    else if (waitingProxy)
        phase = "supplying";
    else
        phase = "provisioning";
    if (state.removing) {
        phase = "provisioning";
        if (top.rank < 3)
            top = {"removing", "Đang gỡ nhóm provider khỏi 9Router.", "", false, 1};
    }
    J reason = nullptr;
    if (phase != "ready") {
        if (top.code.empty())
            top = {"provisioning", "Đang thiết lập.", "", false, 0};
        reason = {{"code", top.code}, {"message", top.message}};
        if (!top.action.empty())
            reason["action"] = top.action;
    }
    J result = state.fleet.json();
    result.update(J{{"phase", phase},
                    {"ready", ready},
                    {"desired", desired},
                    {"reason", reason},
                    {"nextAttemptAt", facts.nextAttemptAt},
                    {"removing", state.removing},
                    {"replacements", state.replacements},
                    {"members", members}});
    return result;
}
} // namespace anydrip
