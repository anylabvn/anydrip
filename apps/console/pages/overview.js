import { h, button } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { createFacts } from "../lib/facts.js";
import { pane, link } from "../lib/pane.js";
import { ago, fullTime, ms, num, ofLimit, ratio, rate, until } from "../lib/format.js";
import { badge, label, topError } from "../lib/labels.js";
import { toast } from "../lib/dialog.js";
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
      { id: "message", label: "Vấn đề", min: 260, get: (row) => row.message },
      { id: "action", label: "Cần làm", min: 260, get: (row) => row.action || { text: "Tự xử lý, không cần làm gì", tone: "muted" } },
      { id: "since", label: "Từ", width: 96, num: true, get: (row) => ({ text: ago(row.since), title: fullTime(row.since) }) },
    ],
  });
  const fleets = createTable({
    key: (row) => row.id, label: "Nhóm provider", empty: "Chưa có nhóm nào. Tạo nhóm để bắt đầu.", onOpen: (row) => (location.hash = fleetHref(row.id)),
    columns: [
      { id: "name", label: "Nhóm", min: 82, get: (row) => ({ text: row.name, href: fleetHref(row.id) }) },
      { id: "ready", label: "Sẵn sàng", width: 72, num: true, get: (row) => row.ready + " / " + row.desired },
      { id: "phase", label: "Trạng thái", width: 112, get: (row) => ({ ...badge("phase", row.phase), title: row.reason?.message }) },
      { id: "next", label: "Thử lại", width: 82, num: true, get: (row) => (row.nextAttemptAt ? until(row.nextAttemptAt) : none) },
    ],
  });
  const supply = createFacts([
    ["Dùng được", ({ supply }) => num(supply?.usable), ({ supply }) => supply && "cần " + num(supply.demand) + (supply.deficit > 0 ? ", thiếu " + num(supply.deficit) : "")],
    ["Đang kiểm tra", ({ supply }) => num(supply?.checking), ({ supply }) => supply && "trong " + num(supply.total) + " proxy đã biết"],
    ["Bộ nhớ AnyDrip", ({ process }) => num(process?.ramMiB), () => "MiB"],
    ["CPU AnyDrip", ({ process }) => num(process?.cpu, 1), () => "%"],
  ], "Proxy và tài nguyên");
  const charts = chartGroup(["rates", "load", "errors", "p95", "usable"], "overview-charts");
  const problemPane = pane("Vấn đề", { links: [link("Mọi sự kiện", "#events")] }, problems.root);
  const address = h("code");
  const copy = button("Chép", () => navigator.clipboard.writeText(address.textContent).then(() => toast("Đã chép địa chỉ."), () => toast("Trình duyệt không cho chép.", "error")));
  const addressBox = h("span", { class: "address", hidden: true }, "Địa chỉ cho ứng dụng ", address, copy);
  return {
    title: "Tổng quan",
    links: [addressBox],
    root: h("div", { class: "overview" },
      problemPane, pane("Đường đi của yêu cầu", { links: [link("Xem từng yêu cầu", "#requests")] }, path.root),
      h("div", { class: "split" }, charts.root, h("div", { class: "side" },
        pane("Nhóm provider", { links: [link("Tạo nhóm", "#fleets/new")] }, fleets.root),
        pane("Proxy và tài nguyên", { links: [link("Chi tiết", "#supply")], className: "fit" }, supply.root)))),
    update({ snapshot }) {
      if (!snapshot) return;
      addressBox.hidden = !snapshot.input?.baseUrl;
      address.textContent = snapshot.input?.baseUrl || "";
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
