import { val, api, readFields } from "../../ui.js";

export const supportedActions = ["network", "connect", "rt"];
export async function handleRouter(a, k, context) {
  const { runtime, notify, navigate } = context;
  switch (a) {
    case "network":
    case "connect":
    case "rt": {
      const action = a === "network" ? "save" : a === "connect" ? "connect" : k;
      if (
        [
          "save",
          "update",
          "restart",
          "stop",
          "rollback",
          "restartGateway",
        ].includes(action) &&
        !confirm(
          action === "rollback"
            ? "Khôi phục cả dữ liệu tại thời điểm trước khi nâng cấp?"
            : "Tiếp tục thao tác " + action + "?",
        )
      )
        return;
      if (action === "update")
        notify("Đang tải, kiểm tra và chuyển phiên bản…");
      const r = await api("runtime", {
        action,
        ...(a === "network"
          ? { body: readFields(runtime.settings) }
          : a === "connect"
            ? { password: val("password") }
            : {}),
      });
      if (r.restarting) {
        notify("Đang khởi động lại…");
        if (+location.port === r.adminPort) {
          await new Promise((resolve) => setTimeout(resolve, 1200));
          for (let n = 0; n < 60; n++) {
            try {
              const info = await api("runtime", { action: "status" });
              if (!info.busy) {
                await navigate();
                notify(info.fault || "Đã khởi động lại");
                return;
              }
            } catch {}
            await new Promise((resolve) => setTimeout(resolve, 600));
          }
          throw Error("Chưa kết nối lại được, kiểm tra cổng ứng dụng");
        }
        setTimeout(
          () =>
            location.replace(
              "http://127.0.0.1:" +
                r.adminPort +
                "/?reload=" +
                Date.now() +
                "#settings",
            ),
          4000,
        );
        return;
      }
      return true;
    }
  }
}
