import { h, button, setText } from "../lib/dom.js";
import { createFacts } from "../lib/facts.js";
import { createPill, createMetric } from "../lib/cards.js";
import { createSection } from "../lib/section.js";
import { createPoolMap, poolStats } from "../lib/pool.js";
import { ms, num, rate, span } from "../lib/format.js";
import { badge } from "../lib/labels.js";
import { toast } from "../lib/dialog.js";
import { directory, onDirectory } from "../lib/directory.js";
import { routerState } from "../shell/statusbar.js";
import { fleetHref } from "../shell/routes.js";

const areaPage = { router: "#router", supply: "#supply", fleet: "#fleets", system: "#system" };

export function inputState(input) {
  if (input.draining) return { text: "Đang chờ dừng", tone: "warn" };
  if (input.paused) return { text: "Tạm dừng nhận", tone: "warn" };
  return { text: "Đang nhận", tone: "ok" };
}

// One row per hop: the state first, then the few numbers that tell how that hop is doing.
function hops({ input, router, output }) {
  const { http, tunnel } = output || {};
  return [
    input && { id: "input", name: "Relay đầu vào", href: "#input", state: inputState(input), active: input.active, limit: input.limits?.active, queued: input.queued, speed: rate(input.rate?.rps), total: input.totals?.received, failed: input.totals?.failed, latency: input.latency },
    router && { id: "router", name: "9Router", href: "#router", state: routerState(router), active: router.active, limit: router.limit, speed: rate(router.rate?.rps), total: router.totals?.attempts, failed: router.totals?.failed, latency: router.latency },
    http && { id: "http", name: "Relay đầu ra: HTTP", href: "#output", state: null, active: http.active, limit: http.limit, speed: rate(http.rate?.rps), total: http.totals?.attempts, failed: http.totals?.failed, latency: http.latency },
    tunnel && { id: "tunnel", name: "Relay đầu ra: mở kết nối", href: "#output", state: null, active: tunnel.active, limit: tunnel.limit, total: tunnel.totals?.requests, failed: tunnel.totals?.failed, latency: tunnel.setup },
  ].filter(Boolean);
}

function hopParts(hop) {
  const parts = [];
  if (hop.id === "input") parts.push(num(hop.active) + " / " + num(hop.limit) + " đang chạy", num(hop.queued) + " đang chờ");
  else parts.push(num(hop.active) + (hop.limit != null ? " / " + num(hop.limit) : "") + " đang chạy");
  if (hop.speed) parts.push(hop.speed + "/giây");
  parts.push(num(hop.total) + " lượt");
  parts.push(hop.failed ? num(hop.failed) + " lỗi" : "0 lỗi");
  if (hop.latency?.p95Ms != null) parts.push("p95 " + ms(hop.latency.p95Ms));
  return parts;
}

function createHopRows() {
  const root = h("div", { class: "rows" });
  return {
    root,
    update(snapshot) {
      root.replaceChildren(...hops(snapshot).map((hop) => h("div", { class: "row" },
        h("div", { class: "row-label" }, h("a", { href: hop.href }, hop.name)),
        h("div", { class: "row-value" },
          hop.state ? h("span", { class: "badge tone-" + (hop.state.tone || "muted") }, hop.state.text) : null,
          h("span", null, hopParts(hop).join(" · "))))));
    },
  };
}

function createFleetList() {
  const root = h("div", { class: "rows" });
  let signature = "";
  return {
    root,
    update(fleets) {
      const list = fleets || [];
      const next = JSON.stringify(list.map((fleet) => [fleet.id, fleet.name, fleet.phase, fleet.ready, fleet.desired, fleet.provider?.name, fleet.upstream?.models?.length, fleet.reason?.message]));
      if (next === signature) return;
      signature = next;
      if (!list.length) {
        root.replaceChildren(h("div", { class: "row" }, h("div", { class: "row-label" }, "Chưa có nhóm"), h("div", { class: "row-value muted" }, "Tạo nhóm để bắt đầu.")));
        return;
      }
      root.replaceChildren(...list.map((fleet) => {
        const state = badge("phase", fleet.phase);
        return h("div", { class: "row" },
        h("div", { class: "row-label" }, h("a", { href: fleetHref(fleet.id) }, fleet.name)),
        h("div", { class: "row-value" },
          state ? h("span", { class: "badge tone-" + (state.tone || "muted") }, state.text) : null,
          h("span", null, fleet.ready + " / " + fleet.desired + " sẵn sàng"),
          fleet.upstream?.models ? h("span", { class: "sep" }, "·") : null,
          fleet.upstream?.models ? h("span", { class: "muted" }, fleet.upstream.models.length + " mô hình") : null,
          fleet.reason?.message ? h("span", { class: "muted", title: [fleet.reason.message, fleet.reason.action].filter(Boolean).join(" ") }, "· " + fleet.reason.message) : null));
      }));
    },
  };
}

function createProblems() {
  const root = h("div", { class: "problem-list" });
  let signature = "";
  return {
    root,
    update(problems) {
      const list = problems || [];
      const next = JSON.stringify(list.map((item) => [item.severity, item.area, item.message, item.action]));
      if (next === signature) return;
      signature = next;
      root.replaceChildren(...(list.length
        ? list.map((item) => h("div", { class: "problem-row" },
          badge("severity", item.severity),
          h("a", { href: areaPage[item.area] || "#events", title: item.message }, item.message),
          item.action ? h("small", null, item.action) : null))
        : [h("div", { class: "problem-row muted" }, "Không có vấn đề nào.")]));
    },
  };
}

// The top row of the page: what is up, and the numbers an operator glances at first.
function createHero() {
  const relayPill = createPill("AnyDrip");
  const routerPill = createPill("9Router");
  const fleetPill = createPill("Nhóm provider");
  const proxyPill = createPill("Proxy");
  const poolPill = createPill("Pool");
  const pool = createMetric("Cỡ pool", "#fleets", { unit: "provider", bar: true });
  const into = createMetric("Vào mỗi giây", "#input", { spark: "inRps", bar: true });
  const out = createMetric("Ra mỗi giây", "#output", { spark: "outRps" });
  const errors = createMetric("Yêu cầu lỗi", "#events?level=error", { spark: "errors", bars: true });
  const latency = createMetric("Độ trễ p95", "#requests", { spark: "p95Ms" });
  const usable = createMetric("Proxy dùng được", "#supply", { spark: "usable", bar: true });
  const cards = [pool, into, out, errors, latency, usable];
  return {
    root: h("div", { class: "hero" },
      h("div", { class: "pills" }, relayPill.node, routerPill.node, fleetPill.node, proxyPill.node, poolPill.node),
      h("div", { class: "cards" }, cards.map((card) => card.node))),
    update({ input, router, fleets, supply, series }) {
      relayPill.set(input ? inputState(input) : null);
      routerPill.set(routerState(router));
      const active = (fleets || []).filter((fleet) => fleet.phase !== "paused");
      const readyFleets = active.filter((fleet) => fleet.phase === "ready").length;
      const blocked = active.some((fleet) => fleet.phase === "blocked");
      fleetPill.set(active.length
        ? { text: readyFleets + " / " + active.length + " đủ", tone: blocked ? "error" : readyFleets < active.length ? "warn" : "ok" }
        : { text: "chưa có nhóm", tone: "warn" });
      proxyPill.set(!supply ? null
        : { text: num(supply.usable) + " / cần " + num(supply.demand), tone: supply.deficit > 0 ? "warn" : "ok" });
      const stats = poolStats(fleets);
      poolPill.set(stats.desired ? { text: stats.ready + " / " + stats.desired, tone: stats.ready < stats.desired ? "warn" : "ok" } : null);
      pool.set(stats.desired ? stats.ready + " / " + stats.desired : "—", stats.fleets ? stats.fleets + " nhóm · " + stats.enabled + " đang chạy" : "chưa có nhóm", blocked ? "error" : stats.ready < stats.desired ? "warn" : "ok");
      pool.setBar(stats.ready, stats.desired || 1, "sẵn sàng " + stats.ready + " / " + stats.desired + " provider", stats.ready < stats.desired ? "warn" : "ok");
      const last = series?.points?.at(-1) || {};
      const limits = input?.limits || {};
      into.set(rate(last.inRps) || "—", series ? "trung bình " + rate(points(series, "inRps")) + "/giây" : "", "ok");
      into.setBar(last.inRps || 0, limits.maxPerSecond ?? 0, limits.maxPerSecond ? "giới hạn " + num(limits.maxPerSecond) + " yêu cầu/giây" : "không giới hạn");
      into.sparkline(series);
      out.set(rate(last.outRps) || "—", series ? "trung bình " + rate(points(series, "outRps")) + "/giây" : "", "ok");
      out.sparkline(series);
      const count = (series?.points || []).reduce((sum, point) => sum + (point.errors || 0), 0);
      errors.set(num(count), series ? "trong " + span(series.points.length * series.stepSec * 1000) + " gần nhất" : "", count ? "error" : "ok");
      errors.sparkline(series);
      latency.set(ms(last.p95Ms) || "—", "", "ok");
      latency.sparkline(series);
      usable.set(num(supply?.usable), supply ? "cần " + num(supply.demand) + (supply.deficit > 0 ? ", thiếu " + num(supply.deficit) : "") : "", supply?.deficit > 0 ? "warn" : "ok");
      usable.setBar(supply?.usable || 0, supply?.demand || 0, supply ? "dùng được " + num(supply.usable) + " / cần " + num(supply.demand) : "", supply?.deficit > 0 ? "warn" : "ok");
      usable.sparkline(series);
    },
  };
}
function points(series, key) {
  const values = series.points.map((point) => point[key]).filter((value) => typeof value === "number");
  return values.length ? values.reduce((sum, value) => sum + value, 0) / values.length : null;
}

export function mount() {
  const hero = createHero();
  const fault = h("div", { class: "fault-banner", role: "alert", hidden: true }, h("b", null, "Sự cố"), h("span"), h("a", { href: "#events?level=error" }, "Xem và xử lý"));
  const hopRows = createHopRows();
  const fleetList = createFleetList();
  const problems = createProblems();
  const supply = createFacts([
    ["Dùng được", ({ supply }) => num(supply?.usable), ({ supply }) => supply && "cần " + num(supply.demand) + (supply.deficit > 0 ? ", thiếu " + num(supply.deficit) : "")],
    ["Đang kiểm tra", ({ supply }) => num(supply?.checking), ({ supply }) => supply && "trong " + num(supply.total) + " proxy đã biết"],
    ["Bộ nhớ AnyDrip", ({ process }) => num(process?.ramMiB), () => "MiB"],
    ["CPU AnyDrip", ({ process }) => num(process?.cpu, 1), () => "%"],
  ], "Proxy và tài nguyên");
  const poolMap = createPoolMap();
  const address = h("code");
  const copy = button("Chép", () => navigator.clipboard.writeText(address.textContent).then(() => toast("Đã chép địa chỉ."), () => toast("Trình duyệt không cho chép.", "error")));
  const addressBox = h("span", { class: "address", hidden: true }, "Địa chỉ cho ứng dụng ", address, copy);
  const stopDirectory = onDirectory(() => { poolMap.update(directory.fleets); if (directory.fleets?.length) fleetList.update(directory.fleets); });
  const link = (text, href) => h("a", { href }, text);
  return {
    title: "Tổng quan",
    links: [addressBox],
    root: h("div", { class: "overview" },
      hero.root,
      fault,
      createSection("Đường đi của yêu cầu", { links: [link("Xem từng yêu cầu", "#requests")] }, hopRows.root).root,
      createSection("Nhóm provider", { links: [link("Phương án tối ưu", "#optimize"), link("Tạo nhóm", "#fleets/new")] }, fleetList.root).root,
      createSection("Pool provider", { links: [link("Phương án tối ưu", "#optimize")] }, poolMap.root).root,
      createSection("Vấn đề", { links: [link("Mọi sự kiện", "#events")] }, problems.root).root,
      createSection("Proxy và tài nguyên", { open: false, links: [link("Chi tiết", "#supply")] }, supply.root).root),
    update({ snapshot }) {
      if (!snapshot) return;
      addressBox.hidden = !snapshot.input?.baseUrl;
      address.textContent = snapshot.input?.baseUrl || "";
      hero.update(snapshot);
      hopRows.update(snapshot);
      fleetList.update(directory.fleets?.length ? directory.fleets : snapshot.fleets);
      problems.update(snapshot.problems);
      const list = snapshot.problems || [];
      fault.hidden = !list.length;
      if (list.length) setText(fault.children[1], list[0].message + (list.length > 1 ? " (+" + (list.length - 1) + " vấn đề khác)" : ""));
      supply.update(snapshot);
      poolMap.update(directory.fleets);
    },
    destroy() { stopDirectory(); },
  };
}
