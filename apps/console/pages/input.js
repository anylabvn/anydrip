import { h, button } from "../lib/dom.js";
import { createFacts, latencyRows } from "../lib/facts.js";
import { pane, link } from "../lib/pane.js";
import { ms, num, rate, ratio } from "../lib/format.js";
import { watchRequests } from "../lib/requests.js";
import { copyText } from "../lib/cell.js";
import { toast } from "../lib/dialog.js";
import { createPill, createMetric } from "../lib/cards.js";
import { createStage } from "../lib/stage.js";
import { createSection } from "../lib/section.js";
import { errorsPane, requestTable, settingsPane } from "./shared.js";
import { inputState } from "./overview.js";

const limitNote = (value, unit) => (value == null ? null : value === 0 ? "không giới hạn" : "giới hạn " + num(value) + unit);

// The at-a-glance row: relay state plus the six load numbers of the moment.
function createHero() {
  const statePill = createPill("Relay vào");
  const active = createMetric("Đang chạy", "#input", { bar: true, icon: "activity" });
  const queued = createMetric("Đang chờ", "#input", { bar: true, icon: "clock" });
  const perSecond = createMetric("Mỗi giây", "#input", { bar: true, icon: "trendUp" });
  const perMinute = createMetric("Mỗi phút", "#input", { bar: true, icon: "gauge" });
  const oldest = createMetric("Chờ lâu nhất", "#input", { icon: "clock" });
  const latency = createMetric("p95 nhận→trả", "#requests", { icon: "gauge" });
  const cards = [active, queued, perSecond, perMinute, oldest, latency];
  return {
    root: h("div", { class: "hero" },
      h("div", { class: "pills" }, statePill.node),
      h("div", { class: "cards" }, cards.map((card) => card.node))),
    update(input) {
      statePill.set(inputState(input));
      const full = (value, limit) => (limit ? value >= limit : false);
      active.set(num(input.active) + (input.limits?.active ? " / " + input.limits.active : ""), limitNote(input.limits?.active, ""), full(input.active, input.limits?.active) ? "warn" : "ok");
      active.setBar(input.active || 0, input.limits?.active || 1, "đang chạy " + num(input.active) + " / " + num(input.limits?.active));
      queued.set(num(input.queued) + (input.limits?.queue ? " / " + input.limits.queue : ""), limitNote(input.limits?.queue, ""), full(input.queued, input.limits?.queue) ? "warn" : "ok");
      queued.setBar(input.queued || 0, input.limits?.queue || 1, "đang chờ " + num(input.queued) + " / " + num(input.limits?.queue));
      perSecond.set(rate(input.rate?.rps) || "0", limitNote(input.limits?.maxPerSecond, ""), "ok");
      perSecond.setBar(input.rate?.rps || 0, input.limits?.maxPerSecond ?? 0, limitNote(input.limits?.maxPerSecond, " yêu cầu/giây") || "");
      perMinute.set(num(input.rate?.rpm), limitNote(input.limits?.maxPerMinute, ""), "ok");
      perMinute.setBar(input.rate?.rpm || 0, input.limits?.maxPerMinute ?? 0, limitNote(input.limits?.maxPerMinute, " yêu cầu/phút") || "");
      oldest.set(ms(input.oldestQueuedMs) || "—", "", input.oldestQueuedMs > 30000 ? "warn" : "ok");
      latency.set(ms(input.latency?.p95Ms) || "—", "", "ok");
    },
  };
}

export function mount({ route, setTitle }) {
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
  const latency = createFacts([
    ...latencyRows((input) => input.latency, ms),
    ["Chờ trong hàng (p95)", (input) => ms(input.queueWait?.p95Ms)],
    ["Phản hồi đầu (p95)", (input) => ms(input.ttfb?.p95Ms)],
    ["Thời gian chết (p95)", (input) => ms(input.deadtime?.p95Ms)],
    ["Đỉnh cùng lúc", (input) => num(input.peakActive)],
    ["Đỉnh đang chờ", (input) => num(input.peakQueued)],
  ], "Thời gian xử lý");
  const errors = errorsPane("Lỗi", { area: "request", level: "error" });
  const settings = settingsPane("input");
  const requests = requestTable(["at", "state", "model", "queued", "elapsed", "status", "error"]);
  const baseCode = h("code");
  const baseHint = h("span", { class: "empty-base" }, "Địa chỉ gửi yêu cầu: ", baseCode, button("Chép địa chỉ", async () => {
    if (!baseCode.textContent) return;
    await copyText(baseCode.textContent);
    toast("Đã chép địa chỉ.");
  }));
  const watch = watchRequests((rows) => requests.update(rows, "Chưa có yêu cầu nào. Gửi yêu cầu tới địa chỉ bên dưới để bắt đầu.", null, { icon: "requests", title: "Chưa có yêu cầu nào", hint: baseCode.textContent ? baseHint : null }));
  let view;
  const stage = createStage({
    page: "input", title: "Relay đầu vào", area: "input",
    onTitle: (title) => { view.title = title; setTitle(title); },
    monitor: h("div", { class: "hop-page" },
      h("p", { class: "page-note" }, "Yêu cầu từ ứng dụng đi qua đây trước khi sang 9Router. Số liệu tính từ lúc khởi động; biểu đồ theo thời gian ở mục Biểu đồ."),
      hero.root,
      createSection("Từ lúc khởi động", {}, totals.root).root,
      createSection("Thời gian xử lý", {}, latency.root).root,
      h("div", { class: "split" }, pane("Yêu cầu gần đây", { links: [link("Lọc và xem đủ", "#requests")] }, requests.root), h("div", { class: "side" }, errors.root, settings.root))),
  });
  view = {
    title: "Relay đầu vào",
    links: [link("9Router", "#router"), link("Biểu đồ", "#charts")],
    root: stage.root,
    route(next) {
      stage.show(next.args[0] === "config" ? "config" : "monitor", next);
      view.title = stage.title();
      return true;
    },
    update({ snapshot }) {
      const input = snapshot?.input;
      if (!input) return;
      baseCode.textContent = input.baseUrl || "";
      hero.update(input);
      totals.update(input);
      latency.update(input);
      errors.update(input.errors);
      watch.update(snapshot);
    },
    destroy() { watch.stop(); settings.destroy(); stage.destroy(); },
  };
  view.route(route);
  return view;
}
