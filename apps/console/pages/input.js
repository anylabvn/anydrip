import { h, button } from "../lib/dom.js";
import { createFacts, latencyRows } from "../lib/facts.js";
import { pane, link } from "../lib/pane.js";
import { ms, num, rate, ratio } from "../lib/format.js";
import { api } from "../lib/api.js";
import { attempt, confirmAction } from "../lib/dialog.js";
import { refresh } from "../lib/store.js";
import { watchRequests } from "../lib/requests.js";
import { createPill, createMetric } from "../lib/cards.js";
import { configHref } from "../shell/routes.js";
import { chartGroup, errorsPane, requestTable, settingsPane } from "./shared.js";
import { inputState } from "./overview.js";

const limitNote = (value, unit) => (value == null ? null : value === 0 ? "không giới hạn" : "giới hạn " + num(value) + unit);

// The at-a-glance row: relay state plus the six load numbers of the moment.
function createHero() {
  const statePill = createPill("Relay vào");
  const active = createMetric("Đang chạy", "#input");
  const queued = createMetric("Đang chờ", "#input");
  const perSecond = createMetric("Mỗi giây", "#input");
  const perMinute = createMetric("Mỗi phút", "#input");
  const oldest = createMetric("Chờ lâu nhất", "#input");
  const latency = createMetric("p95 nhận→trả", "#requests");
  const cards = [active, queued, perSecond, perMinute, oldest, latency];
  return {
    root: h("div", { class: "hero" },
      h("div", { class: "pills" }, statePill.node),
      h("div", { class: "cards" }, cards.map((card) => card.node))),
    update(input) {
      statePill.set(inputState(input));
      const full = (value, limit) => (limit ? value >= limit : false);
      active.set(num(input.active) + (input.limits?.active ? " / " + input.limits.active : ""), limitNote(input.limits?.active, ""), full(input.active, input.limits?.active) ? "warn" : "ok");
      queued.set(num(input.queued) + (input.limits?.queue ? " / " + input.limits.queue : ""), limitNote(input.limits?.queue, ""), full(input.queued, input.limits?.queue) ? "warn" : "ok");
      perSecond.set(rate(input.rate?.rps) || "0", limitNote(input.limits?.maxPerSecond, ""), "ok");
      perMinute.set(num(input.rate?.rpm), limitNote(input.limits?.maxPerMinute, ""), "ok");
      oldest.set(ms(input.oldestQueuedMs) || "—", "", input.oldestQueuedMs > 30000 ? "warn" : "ok");
      latency.set(ms(input.latency?.p95Ms) || "—", "", "ok");
    },
  };
}

export function mount() {
  const hero = createHero();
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
      hero.root,
      h("div", { class: "columns two" }, pane("Từ lúc khởi động", {}, totals.root), pane("Thời gian xử lý", {}, latency.root)),
      charts.root,
      h("div", { class: "split" }, pane("Yêu cầu gần đây", { links: [link("Lọc và xem đủ", "#requests")] }, requests.root), h("div", { class: "side" }, errors.root, settings.root))),
    update({ snapshot }) {
      const input = snapshot?.input;
      if (!input) return;
      paused = !!input.paused;
      pause.textContent = paused ? "Nhận lại yêu cầu" : "Tạm dừng nhận";
      hero.update(input);
      totals.update(input);
      latency.update(input);
      errors.update(input.errors);
      watch.update(snapshot);
      charts.update(snapshot.series);
    },
    destroy() { watch.stop(); charts.destroy(); settings.destroy(); },
  };
}
