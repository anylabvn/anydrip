import { h, button } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { createFacts } from "../lib/facts.js";
import { retryCell } from "../lib/cell.js";
import { pane, link } from "../lib/pane.js";
import { ago, fullTime, ms, num, ofLimit, ratio, rate, span } from "../lib/format.js";
import { badge, label, topError } from "../lib/labels.js";
import { toast } from "../lib/dialog.js";
import { createPill, createMetric } from "../lib/cards.js";
import { routerState } from "../shell/statusbar.js";
import { fleetHref } from "../shell/routes.js";
import { chartGroup } from "./shared.js";

const areaPage = { router: "#router", supply: "#supply", fleet: "#fleets", system: "#system" };

// One row per hop. Counters stay separate because one request may cause several sends further on.
function hops({ input, router, output }) {
  const { http, tunnel } = output || {};
  return [
    input && { id: "input", name: "Relay đầu vào", href: "#input", state: inputState(input), active: input.active, limit: input.limits?.active, queued: input.queued, speed: rate(input.rate?.rps), total: input.totals?.received, failed: input.totals?.failed, latency: input.latency, errors: input.errors },
    router && { id: "router", name: "9Router", href: "#router", state: routerState(router), active: router.active, limit: router.limit, speed: rate(router.rate?.rps), total: router.totals?.attempts, failed: router.totals?.failed, latency: router.latency, errors: router.errors },
    http && { id: "http", name: "Relay đầu ra: HTTP", href: "#output", state: null, active: http.active, limit: http.limit, speed: rate(http.rate?.rps), total: http.totals?.attempts, failed: http.totals?.failed, latency: http.latency, errors: http.errors },
    tunnel && { id: "tunnel", name: "Relay đầu ra: mở kết nối", href: "#output", state: null, active: tunnel.active, limit: tunnel.limit, total: tunnel.totals?.requests, failed: tunnel.totals?.failed, latency: tunnel.setup, errors: tunnel.errors },
  ].filter(Boolean);
}
export function inputState(input) {
  if (input.draining) return { text: "Đang chờ dừng", tone: "warn" };
  if (input.paused) return { text: "Tạm dừng nhận", tone: "warn" };
  return { text: "Đang nhận", tone: "ok" };
}
const none = { text: "\u00a0", title: "Không áp dụng" };

// The top row of the page: what is up, and the numbers an operator glances at first.
function createHero() {
  const relayPill = createPill("AnyDrip");
  const routerPill = createPill("9Router");
  const fleetPill = createPill("Nhóm provider");
  const proxyPill = createPill("Proxy");
  const ready = createMetric("Provider sẵn sàng", "#fleets");
  const usable = createMetric("Proxy dùng được", "#supply", { spark: "usable" });
  const into = createMetric("Vào mỗi giây", "#input", { spark: "inRps" });
  const out = createMetric("Ra mỗi giây", "#output", { spark: "outRps" });
  const errors = createMetric("Yêu cầu lỗi", "#events?level=error", { spark: "errors", bars: true });
  const latency = createMetric("Độ trễ p95", "#requests", { spark: "p95Ms" });
  const cards = [ready, usable, into, out, errors, latency];
  return {
    root: h("div", { class: "hero" },
      h("div", { class: "pills" }, relayPill.node, routerPill.node, fleetPill.node, proxyPill.node),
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
      const readySum = (fleets || []).reduce((sum, fleet) => sum + fleet.ready, 0);
      const desiredSum = (fleets || []).reduce((sum, fleet) => sum + fleet.desired, 0);
      ready.set(desiredSum ? readySum + " / " + desiredSum : "—", active.length ? readyFleets + " / " + active.length + " nhóm đủ" : "", blocked ? "error" : readySum < desiredSum ? "warn" : "ok");
      usable.set(num(supply?.usable), supply ? "cần " + num(supply.demand) + (supply.deficit > 0 ? ", thiếu " + num(supply.deficit) : "") : "", supply?.deficit > 0 ? "warn" : "ok");
      usable.sparkline(series);
      const last = series?.points?.at(-1) || {};
      into.set(rate(last.inRps) || "—", series ? "trung bình " + rate(points(series, "inRps")) + "/giây" : "", "ok");
      into.sparkline(series);
      out.set(rate(last.outRps) || "—", series ? "trung bình " + rate(points(series, "outRps")) + "/giây" : "", "ok");
      out.sparkline(series);
      const count = (series?.points || []).reduce((sum, point) => sum + (point.errors || 0), 0);
      errors.set(num(count), series ? "trong " + span(series.points.length * series.stepSec * 1000) + " gần nhất" : "", count ? "error" : "ok");
      errors.sparkline(series);
      latency.set(ms(last.p95Ms) || "—", "", "ok");
      latency.sparkline(series);
    },
  };
}
function points(series, key) {
  const values = series.points.map((point) => point[key]).filter((value) => typeof value === "number");
  return values.length ? values.reduce((sum, value) => sum + value, 0) / values.length : null;
}

export function mount() {
  const path = createTable({
    key: (row) => row.id, label: "Đường đi của yêu cầu",
    columns: [
      { id: "name", label: "Chặng", width: 172, get: (row) => ({ text: row.name, href: row.href }) },
      { id: "state", label: "Trạng thái", width: 128, get: (row) => row.state || none },
      { id: "active", label: "Đang chạy", width: 90, num: true, get: (row) => ofLimit(row.active, row.limit) },
      { id: "queued", label: "Đang chờ", width: 74, num: true, get: (row) => (row.id === "input" ? num(row.queued) : none) },
      { id: "speed", label: "Mỗi giây", width: 70, num: true, get: (row) => (row.id === "tunnel" ? none : row.speed) },
      { id: "total", label: "Số lượt", width: 80, num: true, get: (row) => num(row.total) },
      { id: "failed", label: "Lỗi", width: 64, num: true, get: (row) => ({ text: num(row.failed), tone: row.failed ? "error" : null }) },
      { id: "share", label: "Tỷ lệ lỗi", width: 72, num: true, get: (row) => ratio(row.failed, row.total) },
      { id: "p50", label: "p50", width: 72, num: true, get: (row) => ms(row.latency?.p50Ms) },
      { id: "p95", label: "p95", width: 72, num: true, get: (row) => ms(row.latency?.p95Ms) },
      { id: "p99", label: "p99", width: 72, num: true, get: (row) => ms(row.latency?.p99Ms) },
      { id: "error", label: "Lỗi nhiều nhất", min: 184, get: (row) => topError(row.errors) },
    ],
  });
  const problems = createTable({
    key: (row) => [row.area, row.fleet, row.message].join("|"), label: "Vấn đề", empty: "Không có vấn đề nào.",
    columns: [
      { id: "severity", label: "Mức", width: 78, get: (row) => badge("severity", row.severity) },
      { id: "area", label: "Nơi", width: 130, get: (row) => ({ text: label("area", row.area), href: row.fleet ? fleetHref(row.fleet) : areaPage[row.area] }) },
      { id: "message", label: "Vấn đề", min: 260, wrap: true, get: (row) => row.message },
      { id: "action", label: "Cần làm", min: 260, wrap: true, get: (row) => row.action || { text: "Tự xử lý, không cần làm gì", tone: "muted" } },
      { id: "since", label: "Từ", width: 96, num: true, get: (row) => ({ text: ago(row.since), title: fullTime(row.since) }) },
    ],
  });
  const fleets = createTable({
    key: (row) => row.id, label: "Nhóm provider", empty: "Chưa có nhóm nào. Tạo nhóm để bắt đầu.", onOpen: (row) => (location.hash = fleetHref(row.id)),
    columns: [
      { id: "name", label: "Nhóm", min: 82, get: (row) => ({ text: row.name, href: fleetHref(row.id) }) },
      { id: "ready", label: "Sẵn sàng", width: 72, num: true, get: (row) => row.ready + " / " + row.desired },
      { id: "phase", label: "Trạng thái", width: 112, get: (row) => ({ ...badge("phase", row.phase), title: [row.reason?.message, row.reason?.action].filter(Boolean).join(" ") || undefined }) },
      { id: "next", label: "Thử lại", width: 96, num: true, get: (row) => retryCell(row.nextAttemptAt) },
    ],
  });
  const supply = createFacts([
    ["Dùng được", ({ supply }) => num(supply?.usable), ({ supply }) => supply && "cần " + num(supply.demand) + (supply.deficit > 0 ? ", thiếu " + num(supply.deficit) : "")],
    ["Đang kiểm tra", ({ supply }) => num(supply?.checking), ({ supply }) => supply && "trong " + num(supply.total) + " proxy đã biết"],
    ["Bộ nhớ AnyDrip", ({ process }) => num(process?.ramMiB), () => "MiB"],
    ["CPU AnyDrip", ({ process }) => num(process?.cpu, 1), () => "%"],
  ], "Proxy và tài nguyên");
  const charts = chartGroup(["rates", "load", "errors", "p95", "usable"], "overview-charts");
  const hero = createHero();
  const problemPane = pane("Vấn đề", { links: [link("Mọi sự kiện", "#events")] }, problems.root);
  problemPane.classList.add("problems");
  const address = h("code");
  const copy = button("Chép", () => navigator.clipboard.writeText(address.textContent).then(() => toast("Đã chép địa chỉ."), () => toast("Trình duyệt không cho chép.", "error")));
  const addressBox = h("span", { class: "address", hidden: true }, "Địa chỉ cho ứng dụng ", address, copy);
  return {
    title: "Tổng quan",
    links: [addressBox],
    root: h("div", { class: "overview" },
      hero.root, problemPane, pane("Đường đi của yêu cầu", { links: [link("Xem từng yêu cầu", "#requests")] }, path.root),
      h("div", { class: "split" }, charts.root, h("div", { class: "side" },
        pane("Nhóm provider", { links: [link("Tạo nhóm", "#fleets/new")] }, fleets.root),
        pane("Proxy và tài nguyên", { links: [link("Chi tiết", "#supply")], className: "fit" }, supply.root)))),
    update({ snapshot }) {
      if (!snapshot) return;
      addressBox.hidden = !snapshot.input?.baseUrl;
      address.textContent = snapshot.input?.baseUrl || "";
      hero.update(snapshot);
      path.update(hops(snapshot));
      problems.update(snapshot.problems);
      problemPane.classList.toggle("quiet", !snapshot.problems?.length);
      fleets.update(snapshot.fleets);
      supply.update(snapshot);
      charts.update(snapshot.series);
    },
    destroy: charts.destroy,
  };
}
