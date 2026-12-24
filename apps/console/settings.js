import {
  $,
  all,
  actions,
  button,
  card,
  esc,
  fields,
  line,
  pretty,
  select,
  view,
} from "./ui.js";
import { appearance } from "./appearance.js";
let current = "gateway";
export function showSettings(state, runtime) {
  const c = state.config,
    r = runtime;
  $("#buttons").innerHTML =
    button("jsonSetting", "JSON nâng cao") +
    button("save", "Áp dụng cấu hình", "primary");
  view.innerHTML =
    (r.managed
      ? card(
          "Ứng dụng và bản 9Router riêng",
          line("Đã cài", esc(r.version)) +
            line("Upstream", esc(r.latest || "Chưa kiểm tra")) +
            actions(
              button("rt", "Kiểm tra phiên bản", "", "check") +
                (r.hasUpdate
                  ? button("rt", "Cập nhật", "primary", "update")
                  : "") +
                (r.previous
                  ? button("rt", "Quay về " + r.previous, "danger", "rollback")
                  : ""),
            ) +
            fields(r.settings) +
            "<p>Đặt chu kỳ bằng 0 để tắt kiểm tra. Lưu mục này sẽ khởi động lại gateway.</p>" +
            actions(
              button("network", "Lưu cổng và ứng dụng", "primary") +
                button("rt", "Khởi động lại gateway", "", "restartGateway"),
            ) +
            (r.fault ? pretty(r.fault) : ""),
        )
      : "") +
    card(
      "Giới hạn request",
      fields(c, [
        "rps",
        "rpm",
        "active",
        "queue",
        "memoryMiB",
        "graceMs",
        "gapMs",
        "waitMs",
        "deadlineMs",
        "timeoutMs",
        "connectMs",
      ]),
    ) +
    card(
      "Kiểm tra và phục hồi",
      fields(c, [
        "retries",
        "backoffMs",
        "retryBudget",
        "breaker",
        "cooldownMs",
        "initialKiB",
        "bufferKiB",
        "logRows",
      ]),
      select("mode", ["adaptive", "initial", "full", "passthrough"], c.mode),
    ) +
    card(
      "Pool và scanner",
      fields(c, [
        "target",
        "reserve",
        "lowReserve",
        "monitorQuietSec",
        "autoTune",
        "fetchWorkers",
        "checkWorkers",
        "probeMs",
        "quarantine",
        "recovery",
        "freshSec",
      ]),
    ) +
    card(
      "Lịch tác vụ",
      "<p>Đơn vị giây. Đặt 0 để tắt riêng từng tác vụ. Đồng bộ tự động sẽ ghi vào các slot AnyDrip.</p>" +
        fields(c, [
          "fetchSec",
          "healthSec",
          "scanSec",
          "monitorSec",
          "syncSec",
          "providerSec",
        ]) +
        button("save", "Áp dụng cấu hình", "primary"),
    ) +
    card(
      "Preset",
      actions(
        Object.keys(state.presets)
          .map((k) => button("preset", k, "", k))
          .join("") + button("preset", "Thêm hoặc nhập preset"),
      ),
    );

  const tabs = [
    ...(r.managed ? [["runtime", "Ứng dụng", 1]] : []),
    ["gateway", "Gateway", 2],
    ["scanner", "Proxy & lịch", 2],
    ["preset", "Preset", 1],
    ["appearance", "Giao diện", 1],
  ];
  const section = document.createElement("div");
  section.id = "appearance";
  section.innerHTML = card("Giao diện", appearance());
  view.append(section);
  const contents = [...view.children];
  const menu = document.createElement("div");
  menu.className = "tabs";
  menu.innerHTML = tabs
    .map(
      ([id, title]) => '<button data-tab="' + id + '">' + title + "</button>",
    )
    .join("");
  view.prepend(menu);
  const open = (id) => {
    current = id;
    let index = 0;
    for (const [key, , count] of tabs) {
      for (let i = 0; i < count; i++) contents[index++].hidden = key !== id;
    }
    all("[data-tab]").forEach((b) =>
      b.classList.toggle("on", b.dataset.tab === id),
    );
    all("#buttons button").forEach(
      (b) => (b.hidden = !["gateway", "scanner"].includes(id)),
    );
  };
  menu.onclick = (e) => {
    if (e.target.dataset.tab) open(e.target.dataset.tab);
  };
  open(current);
}
