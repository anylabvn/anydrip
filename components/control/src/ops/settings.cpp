#include "ops.hpp"
#include "anydrip/network/transport.hpp"

namespace anydrip::ops {
namespace {
constexpr auto presetRow = "preset:";
constexpr int msPerSecond = 1000;

// The supervisor owns ports, updates and the 9Router timeout; it has to hear about changes.
J managerKeys(const Settings &before, const Settings &after) {
    J changed = J::object();
    const J old = before.values(), next = after.values();
    for (const auto &[key, value] : next.items())
        if ((key.starts_with("system.") || key == "router.apiTimeoutMs") && old.value(key, J()) != value)
            changed[key] = value;
    return changed;
}

// Applies the settings, then answers with `result` once the supervisor (if any) took them.
void applyAndReply(ControlContext &c, Request request, SettingsPtr next, J result) {
    const J changed = managerKeys(*c.settings, *next);
    c.applySettings(std::move(next));
    const auto manager = env("ANYDRIP_MANAGER");
    result["values"] = c.settings->values();
    if (manager.empty() || changed.empty()) {
        request.done()(std::move(result));
        return;
    }
    const int timeout = c.settings->integer("system.managerTimeoutSec") * msPerSecond;
    offload(c, request, [request, manager, timeout, changed, result = std::move(result)]() mutable {
        const auto response = fetch(manager, timeout, "", "POST", dump({{"action", "save"}, {"body", changed}}));
        const J reply = parse(response.data);
        if (!reply.is_object() || reply.contains("error"))
            result = {{"error", "runtime_unavailable"},
                      {"message", "Đã lưu nhưng trình quản lý chưa nhận thay đổi: " +
                                      (reply.is_object() ? str(reply, "message", str(reply, "error"))
                                                         : std::string("không phản hồi."))}};
        else
            result["runtime"] = reply;
        request.done()(std::move(result));
    });
}
}

void schema(ControlContext &, Request request) { request.done()(Settings::schema()); }

void settings(ControlContext &c, Request request) {
    J patch = request.q.value("values", J::object());
    const J reset = request.q.value("reset", J::array());
    if (!patch.is_object() || !reset.is_array())
        throw ApiError("invalid_request", "Cần values là đối tượng và reset là danh sách.");
    for (const auto &key : reset) {
        if (!key.is_string())
            throw ApiError("invalid_request", "reset chỉ chứa tên thiết lập.", "reset");
        patch[key.get<std::string>()] = nullptr;
    }
    if (patch.empty()) {
        request.done()({{"values", c.settings->values()}});
        return;
    }
    auto next = std::make_shared<const Settings>(c.settings->with(patch));
    c.log("system", "settings_changed", {{"count", patch.size()}});
    applyAndReply(c, request, std::move(next), J::object());
}

// A preset is a whole set of values; applying it replaces the current ones.
void presets(ControlContext &c, Request request) {
    const auto action = str(request.q, "action", "list"), name = str(request.q, "name");
    SettingsPtr applied;
    if (action != "list") {
        if (!label(name))
            throw ApiError("invalid_name", "Tên bộ thông số không hợp lệ.", "name");
        const auto row = presetRow + name;
        if (action == "save")
            c.db.put(row, c.settings->overrides());
        else {
            const J stored = c.db.get(row, nullptr);
            if (stored.is_null())
                throw ApiError("unknown_preset", "Không tìm thấy bộ thông số.", "name");
            if (action == "remove")
                c.db.erase(row);
            else if (action == "apply")
                applied = std::make_shared<const Settings>(Settings::from(stored));
            else
                throw ApiError("invalid_action", "Thao tác không được hỗ trợ.", "action");
        }
        c.log("system", "preset_" + action, {{"name", name}});
    }
    J rows = J::array();
    const J saved = c.db.all(presetRow);
    for (const auto &[key, values] : saved.items())
        rows.push_back({{"name", key}, {"values", values}});
    if (applied)
        applyAndReply(c, request, std::move(applied), {{"presets", rows}});
    else
        request.done()({{"presets", rows}, {"values", c.settings->values()}});
}
} // namespace anydrip::ops
