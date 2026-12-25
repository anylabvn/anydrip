import { h, button } from "../lib/dom.js";
import { createFacts, latencyRows } from "../lib/facts.js";
import { pane, link } from "../lib/pane.js";
import { ms, num, rate, ratio } from "../lib/format.js";
import { api } from "../lib/api.js";
import { attempt, confirmAction } from "../lib/dialog.js";
import { refresh } from "../lib/store.js";
import { watchRequests } from "../lib/requests.js";
import { configHref } from "../shell/routes.js";
import { chartGroup, errorsPane, requestTable, settingsPane } from "./shared.js";
import { inputState } from "./overview.js";

const limitNote = (value, unit) => (value == null ? null : value === 0 ? "không giới hạn" : "giới hạn " + num(value) + unit);

export function mount() {
  const load = createFacts([
    ["Trạng thái", (input) => inputState(input)],
    ["Đang chạy", (input) => num(input.active), (input) => limitNote(input.limits?.active, "")],
    ["Đang chờ", (input) => num(input.queued), (input) => limitNote(input.limits?.queue, "")],
    ["Chờ lâu nhất", (input) => ms(input.oldestQueuedMs)],
    ["Mỗi giây", (input) => rate(input.rate?.rps), (input) => limitNote(input.limits?.maxPerSecond, "")],
    ["Mỗi phút", (input) => num(input.rate?.rpm), (input) => limitNote(input.limits?.maxPerMinute, "")],
  ], "Tải hiện tại");
  const share = (key) => ({ totals }) => (totals?.received ? ratio(totals[key], totals.received) : null);
  const totals = createFacts([
    ["Đã nhận", ({ totals }) => num(totals?.received)],
    ["Thành công", ({ totals }) => num(totals?.ok), share("ok")],
    ["Lỗi", ({ totals }) => ({ text: num(totals?.failed), tone: totals?.failed ? "error" : null }), share("failed")],
    ["Bị từ chối", ({ totals }) => ({ text: num(totals?.rejected), tone: totals?.rejected ? "warn" : null }), share("rejected")],
    ["Đã hủy", ({ totals }) => num(totals?.cancelled), share("cancelled")],
    ["Lượt gửi lại", ({ totals }) => num(totals?.retried)],
  ], "Từ lúc khởi động");
  const latency = createFacts(latencyRows((input) => input.latency, ms), "Thời gian xử lý");
  const charts = chartGroup(["rates", "load", "errors"]);
  const errors = errorsPane("Lỗi", { area: "request", level: "error" });
  const settings = settingsPane("input");
  const requests = requestTable(["at", "id", "state", "model", "queued", "elapsed", "status", "error"]);
  const watch = watchRequests((rows) => requests.update(rows));
  let paused = false;
  const pause = button("Tạm dừng nhận", async () => {
    if (!paused && !(await confirmAction("Tạm dừng nhận yêu cầu", "Yêu cầu mới phải chờ trong hàng đợi cho tới khi bạn cho nhận lại. Yêu cầu đang chạy không bị ảnh hưởng.", "Tạm dừng", false))) return;
    await attempt(pause, () => api("queue", { action: paused ? "resume" : "pause" }), paused ? "Đã nhận lại yêu cầu." : "Đã tạm dừng nhận.");
    refresh();
  });
  return {
    title: "Relay đầu vào",
    links: [link("Cấu hình đầu vào", configHref("input"))],
    actions: [pause],
    root: h("div", { class: "hop-page" },
      h("div", { class: "columns three" }, pane("Tải hiện tại", {}, load.root), pane("Từ lúc khởi động", {}, totals.root), pane("Thời gian xử lý", {}, latency.root)),
      charts.root,
      h("div", { class: "split" }, pane("Yêu cầu gần đây", { links: [link("Lọc và xem đủ", "#requests")] }, requests.root), h("div", { class: "side" }, errors.root, settings.root))),
    update({ snapshot }) {
      const input = snapshot?.input;
      if (!input) return;
      paused = !!input.paused;
      pause.textContent = paused ? "Nhận lại yêu cầu" : "Tạm dừng nhận";
      load.update(input);
      totals.update(input);
      latency.update(input);
      errors.update(input.errors);
      watch.update(snapshot);
      charts.update(snapshot.series);
    },
    destroy() { watch.stop(); charts.destroy(); settings.destroy(); },
  };
}
