#include "ops.hpp"

// Process-level controls kept on the IO thread: the input queue and the managed runtime.
namespace anydrip::ops {
namespace {
constexpr int msPerSecond = 1000;
std::atomic_bool managerBusy = false;
}

void queue(ControlContext &c, Request request) {
    const auto action = str(request.q, "action");
    if (action == "pause")
        c.gateway.pause();
    else if (action == "resume")
        c.gateway.resume();
    else if (action == "drain")
        c.gateway.resume(true);
    else if (action == "cancel") {
        if (!c.gateway.cancel(str(request.q, "id")))
            throw ApiError("missing", "Yêu cầu không còn trong hàng đợi.", "id");
    } else
        throw ApiError("invalid_action", "Thao tác hàng đợi không được hỗ trợ.", "action");
    c.post([&c, action] { c.log("system", "queue_" + action); });
    request.done()({{"ok", true}});
}

void runtime(ControlContext &c, Request request) {
    const auto manager = env("ANYDRIP_MANAGER");
    if (manager.empty()) {
        request.done()({{"managed", false}});
        return;
    }
    const auto action = str(request.q, "action");
    if (action == "shutdown-gateway" && str(request.q, "key") == env("ANYDRIP_SHUTDOWN")) {
        if (c.relay)
            c.relay->beginShutdown();
        c.gateway.beginShutdown();
        request.done()(J::object());
        return;
    }
    const bool statusOnly = action == "status";
    if (!statusOnly && managerBusy.exchange(true))
        throw ApiError("runtime_busy", "Đang có thao tác hệ thống khác.");
    // Released when the last copy of the job goes, however the job ended.
    const std::shared_ptr<void> busy =
        statusOnly ? std::shared_ptr<void>()
                   : std::shared_ptr<void>(nullptr, [](void *) { managerBusy = false; });
    // The control thread must stay free while the manager works.
    c.post([&c, request, manager, busy, statusOnly] {
        const int timeout = c.settings->integer("system.managerTimeoutSec") * msPerSecond;
        auto job = [&c, request, manager, timeout, busy] {
            const auto response = fetch(manager, timeout, "", "POST", dump(request.q));
            J reply = parse(response.data);
            std::string extra;
            if (!reply.is_object())
                reply = {{"error", "runtime_unavailable"}, {"message", "Trình quản lý không phản hồi."}};
            if (reply.contains("session")) {
                const auto cookie = str(reply, "session");
                reply.erase("session");
                if (cookie.starts_with("auth_token=") && cookie.find_first_of("\r\n;") == std::string::npos) {
                    setDashboardSession(cookie);
                    extra = "Set-Cookie: " + cookie + "; HttpOnly; SameSite=Lax; Path=/\r\n";
                }
            }
            const auto op = tag(str(request.q, "action"));
            if (op != "status")
                c.post([&c, op, ok = !reply.contains("error")] {
                    c.log("system", "runtime_" + op, {{"ok", ok}});
                });
            request.reply(std::move(reply), extra);
        };
        if (statusOnly)
            postGuarded(c.status, std::move(job), [request] {
                request.done()({{"error", "internal"}, {"message", "Không thực hiện được lệnh này."}});
            });
        else
            offload(c, request, std::move(job));
    });
}
} // namespace anydrip::ops
