import { h, button, setText } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { pane, link } from "../lib/pane.js";
import { createMetric } from "../lib/cards.js";
import { createFacts } from "../lib/facts.js";
import { ms, num, rate, ratio } from "../lib/format.js";
import { badge } from "../lib/labels.js";
import { directory, onDirectory, readDirectory } from "../lib/directory.js";
import { api } from "../lib/api.js";
import { attempt, toast } from "../lib/dialog.js";
import { draft } from "../config/draft.js";
import { reviewAndSave } from "../config/changes.js";
import { describe } from "../config/validate.js";
import { configHref, fleetHref } from "../shell/routes.js";
import { advise, planFor, PER_PROVIDER, poolStats } from "../lib/pool.js";
import { withSpin } from "../lib/spin.js";

const fleetBody = (fleet, count) => ({
  id: fleet.id, name: fleet.name, enabled: fleet.enabled, count,
  upstream: fleet.upstream, proxy: fleet.proxy, identity: fleet.identity, recovery: fleet.recovery,
});

// Writes the chosen pool size for one fleet; the reconciler adds or removes providers to match.
async function setPool(fleet, count, control) {
  const before = fleet.desired ?? fleet.count;
  const ok = await attempt(control, () => api("fleets", { action: "save", fleet: fleetBody(fleet, count) }),
    "Đã đặt cỡ pool " + count + " cho nhóm " + fleet.name + ".",
    before !== count ? { label: "Hoàn tác", run: async () => {
      await api("fleets", { action: "save", fleet: fleetBody(fleet, before) });
      toast("Đã trả cỡ pool " + before + " cho nhóm " + fleet.name + ".");
      readDirectory();
    } } : null);
  if (ok) readDirectory();
  return ok;
}

// Puts the chosen settings into the shared draft and opens the review dialog, so nothing is written unseen.
async function applySettings(entries) {
  for (const [key, value] of entries) draft.set(key, value);
  await reviewAndSave();
}

const valueText = (key, value) => {
  const spec = draft.spec(key);
  return spec ? describe(spec, value) : String(value);
};

function createAdvice() {
  const root = h("div", { class: "advice-list" });
  let signature = "", latestFleets = [];
  return {
    root,
    update({ pool, changes, facts }, fleets) {
      latestFleets = fleets || [];
      const stats = poolStats(fleets);
      const next = JSON.stringify([
        pool.map((item) => [item.id, item.name, item.current, item.suggested, item.tone, item.reason]),
        changes.map((change) => [change.key, change.label, change.current, change.suggested, change.tone, change.reason, change.info]),
        (fleets || []).map((fleet) => [fleet.id, fleet.name, fleet.desired, fleet.count]),
        facts.peakActive, facts.maxActive, facts.peakQueued, facts.rateLimited, stats.desired, stats.ready,
      ]);
      if (next === signature) return;
      signature = next;
      const rows = [];
      for (const item of pool) {
        if (item.suggested === item.current) continue;
        const apply = button("Đặt cỡ pool " + item.suggested, (event) => {
          const fleet = latestFleets.find((row) => row.id === item.id);
          if (fleet) setPool(fleet, item.suggested, event.currentTarget);
        }, { class: "primary" });
        rows.push(h("div", { class: "advice tone-" + item.tone },
          h("div", { class: "advice-main" },
            h("b", null, "Nhóm " + item.name + ": cỡ pool " + item.current + " → " + item.suggested),
            h("span", null, item.reason)),
          apply));
      }
      for (const change of changes) {
        const area = draft.areaOf(change.key);
        const action = change.info
          ? link("Mở thông số", configHref(area, { key: change.key }))
          : button("Đưa vào bản sửa", () => applySettings([[change.key, change.suggested]]));
        rows.push(h("div", { class: "advice tone-" + (change.tone || "warn") },
          h("div", { class: "advice-main" },
            h("b", null, change.label + ": " + valueText(change.key, change.current) + " → " + valueText(change.key, change.suggested)),
            h("span", null, change.reason)),
          action));
      }
      if (!rows.length) {
        rows.push(h("p", { class: "advice-ok" },
          "Cấu hình hiện tại đã tối ưu cho tải hiện tại: cỡ pool " + stats.desired + " provider (sẵn sàng " + stats.ready + "), tải đỉnh "
          + num(facts.peakActive) + " / " + num(facts.maxActive) + " yêu cầu cùng lúc, hàng đợi đỉnh " + num(facts.peakQueued) + ", lỗi 429: " + num(facts.rateLimited) + "."));
      }
      root.replaceChildren(...rows);
    },
  };
}

function createCalculator() {
  const field = (label, value, attrs = {}) => {
    const input = h("input", { type: "number", value: String(value), ...attrs });
    input.addEventListener("input", () => { input.dataset.touched = "1"; update(); });
    const spin = withSpin(input, { min: Number(attrs.min ?? -Infinity), max: Number(attrs.max ?? Infinity), step: Number(attrs.step ?? 1) });
    return { input, node: h("label", { class: "calc-field" }, h("span", null, label), spin) };
  };
  const rps = field("Yêu cầu mỗi giây", 1, { min: "0.1", step: "0.1", class: "num" });
  const latency = field("Thời gian mỗi yêu cầu (ms)", 2500, { min: "100", step: "100", class: "num" });
  const perProvider = field("Yêu cầu cùng lúc mỗi provider", PER_PROVIDER, { min: "1", max: "16", step: "1", class: "num" });
  const spare = field("Provider dự phòng", 1, { min: "0", max: "10", step: "1", class: "num" });
  const facts = createFacts([
    ["Yêu cầu cùng lúc cần", (plan) => num(plan.concurrency)],
    ["Số yêu cầu xử lý cùng lúc", (plan) => num(plan.maxActive)],
    ["Cỡ pool mỗi nhóm", (plan) => num(plan.pool) + " provider"],
    ["Số yêu cầu tối đa mỗi giây", (plan) => num(plan.maxPerSecond)],
    ["Số yêu cầu tối đa mỗi phút", (plan) => num(plan.maxPerMinute)],
    ["Số member thử cho một request", (plan) => num(plan.candidates)],
    ["Proxy cần cho mỗi nhóm", (plan) => num(plan.proxies) + " proxy"],
  ], "Phương án theo tải mong muốn");
  const applySettingsButton = button("Đưa thông số vào bản sửa", async () => {
    const plan = current();
    await applySettings([
      ["input.maxActive", plan.maxActive], ["input.maxPerSecond", plan.maxPerSecond],
      ["input.maxPerMinute", plan.maxPerMinute], ["output.candidatesPerRequest", plan.candidates],
    ]);
  }, { class: "primary" });
  const applyPool = h("div", { class: "calc-pools" });
  const root = h("div", { class: "calculator" },
    h("div", { class: "calc-fields" }, rps.node, latency.node, perProvider.node, spare.node),
    facts.root,
    h("div", { class: "calc-actions" }, applySettingsButton, applyPool));
  let plan = null, fleets = [];
  const current = () => plan || planFor({ rps: 1, latencyMs: 2500 });
  function update() {
    const reserve = draft.saved("proxy.reserve") ?? 3, maxMembers = draft.saved("fleet.maxMembers") ?? 50;
    plan = planFor({
      rps: Math.max(0.1, Number(rps.input.value) || 0.1), latencyMs: Math.max(100, Number(latency.input.value) || 100),
      perProvider: Math.max(1, Number(perProvider.input.value) || PER_PROVIDER), spare: Math.max(0, Number(spare.input.value) || 0),
      reserve, maxMembers,
    });
    facts.update(plan);
    const poolSignature = JSON.stringify([plan.pool, fleets.map((fleet) => [fleet.id, fleet.name])]);
    if (applyPool.poolSignature !== poolSignature) {
      applyPool.poolSignature = poolSignature;
      applyPool.replaceChildren(...fleets.map((fleet) => button("Đặt cỡ pool " + plan.pool + " cho " + fleet.name,
        (event) => setPool(fleet, plan.pool, event.currentTarget), { title: "Lưu cỡ pool " + plan.pool + " cho nhóm " + fleet.name })));
    }
  }
  return {
    root,
    update(nextFleets, defaults) {
      fleets = nextFleets || [];
      if (defaults && document.activeElement !== rps.input && document.activeElement !== latency.input) {
        if (!rps.input.dataset.touched) rps.input.value = String(defaults.rps);
        if (!latency.input.dataset.touched) latency.input.value = String(defaults.latencyMs);
      }
      update();
    },
  };
}

export function mount() {
  const poolCard = createMetric("Cỡ pool", "#fleets", { unit: "provider", bar: true, icon: "fleets" });
  const loadCard = createMetric("Tải đỉnh", "#input", { unit: "yêu cầu cùng lúc", bar: true, icon: "activity" });
  const limitCard = createMetric("Lỗi 429", "#events?level=error", { unit: "lần", icon: "alert" });
  const latencyCard = createMetric("Độ trễ p95", "#requests", { icon: "gauge" });
  const hero = h("div", { class: "cards four" }, poolCard.node, loadCard.node, limitCard.node, latencyCard.node);
  const advice = createAdvice();
  const calculator = createCalculator();
  const poolTable = createTable({
    key: (row) => row.id, label: "Cỡ pool từng nhóm", empty: "Chưa có nhóm nào.",
    columns: [
      { id: "name", label: "Nhóm", width: 140, get: (row) => ({ text: row.name, href: fleetHref(row.id) }), sort: (row) => row.name },
      { id: "phase", label: "Trạng thái", width: 126, get: (row) => badge("phase", row.phase), sort: (row) => row.phase },
      { id: "current", label: "Cỡ pool", width: 76, num: true, get: (row) => num(row.current), sort: (row) => row.current },
      { id: "ready", label: "Sẵn sàng", width: 84, num: true, get: (row) => row.ready + " / " + row.current, sort: (row) => row.ready },
      { id: "target", label: "Đề xuất", width: 76, num: true, get: (row) => ({ text: num(row.suggested), tone: row.suggested !== row.current ? "warn" : null }), sort: (row) => row.suggested },
      { id: "reason", label: "Vì sao", min: 220, wrap: true, get: (row) => row.reason },
      { id: "action", label: "", width: 132,
        make: (row, current) => button("Đặt cỡ pool", (event) => {
          const latest = current();
          const fleet = (directory.fleets || []).find((item) => item.id === latest.id);
          if (fleet) setPool(fleet, latest.suggested, event.currentTarget);
        }),
        refresh(node, row) { node.hidden = row.suggested === row.current; node.textContent = "Đặt cỡ pool " + row.suggested; } },
    ],
  });
  const poolCount = h("span", { class: "note" });
  let lastSnapshot = null;
  const refresh = () => {
    const fleets = directory.fleets || [];
    const stats = poolStats(fleets);
    const result = advise({ snapshot: lastSnapshot, fleets, settings: (key) => draft.saved(key) });
    const { facts } = result;
    poolCard.set(stats.desired ? stats.ready + " / " + stats.desired : "—", stats.fleets + " nhóm · " + stats.enabled + " đang chạy", stats.ready < stats.desired ? "warn" : "ok");
    poolCard.setBar(stats.ready, stats.desired, "sẵn sàng " + stats.ready + " / " + stats.desired + " provider", stats.ready < stats.desired ? "warn" : "ok");
    loadCard.set(facts.maxActive ? num(facts.peakActive) + " / " + num(facts.maxActive) : num(facts.peakActive), "hàng đợi đỉnh " + num(facts.peakQueued), facts.peakActive >= (facts.maxActive || Infinity) * 0.8 ? "warn" : "ok");
    loadCard.setBar(facts.peakActive, facts.maxActive || 1, "đỉnh " + num(facts.peakActive) + " / giới hạn " + num(facts.maxActive));
    limitCard.set(num(facts.rateLimited), facts.rateLimited ? "trong " + facts.points + " điểm gần nhất" : "không có lỗi 429", facts.rateLimited ? "error" : "ok");
    latencyCard.set(ms(facts.p95) || "—", facts.p95 ? "p95 hiện tại" : "chưa có số liệu", "ok");
    advice.update(result, fleets);
    poolTable.update(result.pool, "Tạo nhóm để AnyDrip đề xuất cỡ pool theo tải hiện tại.", result.pool.length ? null : link("Tạo nhóm", "#fleets/new"), result.pool.length ? null : { icon: "fleets", title: "Chưa có nhóm provider" });
    setText(poolCount, num(result.pool.length) + " nhóm");
    calculator.update(fleets, { rps: Math.max(1, Math.round(facts.avgIn * 10) / 10), latencyMs: Math.round(facts.p95 || 2500) });
  };
  const stops = [onDirectory(refresh), draft.subscribe(refresh)];
  return {
    title: "Phương án tối ưu",
    links: [link("Cung cấp proxy", "#supply")],
    root: h("div", { class: "optimize" },
      h("p", { class: "page-note" }, "Đề xuất dựa trên tải thật trong cửa sổ gần nhất; máy tính bên dưới cho tải mong muốn. Mỗi đề xuất chỉ được ghi khi bạn bấm và xác nhận."),
      hero,
      pane("Đề xuất cho tải hiện tại", { links: [link("Tất cả thông số", "#config")] }, advice.root),
      pane("Tính theo tải mong muốn", {}, calculator.root),
      pane("Cỡ pool từng nhóm", { tools: [poolCount], links: [link("Nhóm provider", "#fleets")] }, poolTable.root)),
    update({ snapshot }) {
      lastSnapshot = snapshot;
      refresh();
    },
    destroy() { stops.forEach((stop) => stop()); },
  };
}
