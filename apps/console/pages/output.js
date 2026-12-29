import { h } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { createFacts, latencyRows } from "../lib/facts.js";
import { pane, link } from "../lib/pane.js";
import { directory, proxyAddress, proxyCell } from "../lib/directory.js";
import { ago, bytes, fullTime, ms, num, ofLimit, ratio, until } from "../lib/format.js";
import { badge, errorText } from "../lib/labels.js";
import { createPill, createMetric } from "../lib/cards.js";
import { fleetHref } from "../shell/routes.js";
import { createStage } from "../lib/stage.js";
import { createSection } from "../lib/section.js";
import { errorsPane, settingsPane } from "./shared.js";

const member = (row) => {
  const found = directory.byProxy.get(proxyAddress(row.proxy));
  return found && { text: found.name, href: fleetHref(found.fleet) };
};
const failed = (value) => ({ text: num(value), tone: value ? "error" : null });

// The at-a-glance row: both halves of the output relay and their live numbers.
function createHero() {
  const httpPill = createPill("Relay ra: HTTP");
  const tunnelPill = createPill("Mở kết nối qua proxy");
  const active = createMetric("Đang chạy", "#output", { bar: true, icon: "activity" });
  const sent = createMetric("Đã gửi", "#output", { icon: "arrowUpRight" });
  const errors = createMetric("Lỗi gửi", "#output", { icon: "alert" });
  const latency = createMetric("p50 / p95", "#requests", { icon: "gauge" });
  const opened = createMetric("Mở được", "#output", { icon: "link" });
  const warm = createMetric("Mở sẵn", "#output", { bar: true, icon: "zap" });
  const cards = [active, sent, errors, latency, opened, warm];
  return {
    root: h("div", { class: "hero" },
      h("div", { class: "pills" }, httpPill.node, tunnelPill.node),
      h("div", { class: "cards" }, cards.map((card) => card.node))),
    update({ http, tunnel }) {
      httpPill.set(http && { text: num(http.totals?.failed) ? num(http.totals.failed) + " lỗi" : "đang chạy", tone: http.totals?.failed ? "error" : "ok" });
      tunnelPill.set(tunnel && { text: num(tunnel.totals?.failed) ? num(tunnel.totals.failed) + " hỏng" : "nối tốt", tone: tunnel.totals?.failed ? "error" : "ok" });
      active.set(ofLimit(http?.active, http?.limit), "", "ok");
      active.setBar(http?.active || 0, http?.limit || 1, "đang chạy " + num(http?.active) + " / " + num(http?.limit));
      sent.set(num(http?.totals?.attempts), "", "ok");
      const failedCount = http?.totals?.failed || 0;
      errors.set(num(failedCount), http?.totals?.attempts ? ratio(failedCount, http.totals.attempts) : "", failedCount ? "error" : "ok");
      latency.set(http?.latency ? ms(http.latency.p50Ms) + " / " + ms(http.latency.p95Ms) : "—", "", "ok");
      opened.set(num(tunnel?.totals?.opened), tunnel?.totals?.requests ? ratio(tunnel.totals.opened, tunnel.totals.requests) + " lượt yêu cầu" : "", "ok");
      warm.set(tunnel?.warm ? num(tunnel.warm.ready) + " / " + num(tunnel.warm.target) : "—", tunnel?.warm ? "đang mở " + num(tunnel.warm.pending) : "", tunnel?.warm && tunnel.warm.ready < tunnel.warm.target ? "warn" : "ok");
      warm.setBar(tunnel?.warm?.ready || 0, tunnel?.warm?.target || 1, "mở sẵn " + num(tunnel?.warm?.ready) + " / " + num(tunnel?.warm?.target), tunnel?.warm && tunnel.warm.ready < tunnel.warm.target ? "warn" : "ok");
    },
  };
}

export function mount({ route, setTitle }) {
  const hero = createHero();
  const tunnel = createFacts([
    ["Đang mở", (item) => ofLimit(item.active, item.limit)],
    ["9Router yêu cầu", (item) => num(item.totals?.requests)],
    ["Mở được", (item) => num(item.totals?.opened), (item) => ratio(item.totals?.opened, item.totals?.requests)],
    ["Không mở được", (item) => failed(item.totals?.failed), (item) => ratio(item.totals?.failed, item.totals?.requests)],
    ["Bị từ chối", (item) => num(item.totals?.rejected)],
    ["Mở sẵn", (item) => num(item.warm?.ready), (item) => item.warm && "cần " + num(item.warm.target) + ", đang mở " + num(item.warm.pending)],
    ["Tỷ lệ dùng kết nối mở sẵn", (item) => (item.warmHitRate == null ? null : Math.round(item.warmHitRate * 100) + "%")],
    ["Tỷ lệ thắng khi đua đường ra", (item) => (item.raceWinRate == null ? null : Math.round(item.raceWinRate * 100) + "%")],
    ["Đỉnh phiên mở", (item) => num(item.peakSessions)],
    ["Lần ngắt đường ra", (item) => num(item.routeTrips)],
  ], "Kết nối qua proxy");
  const setup = createFacts(latencyRows((item) => item.setup, ms), "Thời gian mở kết nối");
  const switching = createFacts([
    ["Phản hồi đầu (p95)", (output) => ms(output.http?.ttfb?.p95Ms)],
    ["Thời gian chết (p95)", (output) => ms(output.http?.deadtime?.p95Ms)],
    ["Đổi provider (p95)", (output) => ms(output.http?.failover?.p95Ms)],
    ["Lần đổi provider", (output) => num(output.http?.totals?.failovers)],
    ["Lần gửi lại", (output) => num(output.http?.totals?.switches)],
    ["Đỉnh cùng lúc", (output) => num(output.http?.peakActive)],
    ["Chọn đường ra (p95)", (output) => ms(output.selection?.p95Ms)],
  ], "Gửi lại và đổi provider");
  const routes = createTable({
    key: (row) => row.target + "|" + row.proxy, label: "Đường ra", empty: "Chưa có đường ra nào được dùng.", sort: { id: "active", dir: "desc" },
    columns: [
      { id: "target", label: "Đích", min: 116, get: (row) => ({ text: row.target, mono: true }), sort: (row) => row.target },
      { id: "proxy", label: "Qua proxy", width: 118, get: (row) => (row.proxy ? proxyCell(row.proxy) : { text: "Không qua proxy", tone: "warn" }), sort: (row) => row.proxy },
      { id: "member", label: "Provider", width: 98, get: (row) => member(row) || { text: "Không thuộc nhóm", tone: "muted" }, sort: (row) => member(row)?.text },
      { id: "state", label: "Trạng thái", width: 90, get: (row) => (row.blockedUntil ? { text: "Nghỉ " + until(row.blockedUntil).replace("sau ", ""), tone: "warn" } : badge("route", row.state)), sort: (row) => row.state },
      { id: "active", label: "Đang mở", width: 76, num: true, get: (row) => num(row.inFlight), sort: (row) => row.inFlight },
      { id: "opened", label: "Nối được", width: 76, num: true, get: (row) => num(row.connected), sort: (row) => row.connected },
      { id: "failed", label: "Hỏng", width: 56, num: true, get: (row) => failed(row.failed), sort: (row) => row.failed },
      { id: "setup", label: "Thời gian nối", width: 94, num: true, get: (row) => ms(row.ewmaMs), sort: (row) => row.ewmaMs },
      { id: "up", label: "Gửi", width: 64, num: true, get: (row) => bytes(row.bytesUp), sort: (row) => row.bytesUp },
      { id: "down", label: "Nhận", width: 70, num: true, get: (row) => bytes(row.bytesDown), sort: (row) => row.bytesDown },
      { id: "error", label: "Lỗi gần nhất", width: 112, get: (row) => (row.lastError ? { text: errorText(row.lastError), tone: "error", title: row.lastError } : { text: "Không có", tone: "muted" }) },
      { id: "last", label: "Lần cuối", width: 92, num: true, get: (row) => ({ text: ago(row.lastAt), title: fullTime(row.lastAt) }), sort: (row) => row.lastAt },
    ],
  });
  const errors = errorsPane("Lỗi", { area: "tunnel" });
  const settings = settingsPane("output");
  // Both output parts count their own errors; the same code in both becomes one row.
  const allErrors = ({ http, tunnel }) => {
    const merged = new Map();
    for (const row of [...(http?.errors || []), ...(tunnel?.errors || [])]) {
      const known = merged.get(row.code);
      merged.set(row.code, known ? { code: row.code, count: known.count + row.count, lastAt: Math.max(known.lastAt, row.lastAt) } : row);
    }
    return [...merged.values()];
  };
  let view;
  const stage = createStage({
    page: "output", title: "Relay đầu ra", area: "output",
    onTitle: (title) => { view.title = title; setTitle(title); },
    monitor: h("div", { class: "hop-page" },
      h("p", { class: "page-note" }, "Hai phần của relay đầu ra: gửi yêu cầu qua HTTP tới 9Router và mở kết nối qua proxy. Số liệu tính từ lúc khởi động; biểu đồ theo thời gian ở mục Biểu đồ."),
      hero.root,
      createSection("Kết nối qua proxy", {}, tunnel.root).root,
      createSection("Thời gian mở kết nối", {}, setup.root).root,
      createSection("Gửi lại và đổi provider", {}, switching.root).root,
      pane("Đường ra", { links: [link("Danh sách proxy", "#inventory")], className: "grow" }, routes.root),
      h("div", { class: "columns two low" }, errors.root, settings.root)),
  });
  view = {
    title: "Relay đầu ra",
    links: [link("9Router", "#router"), link("Danh sách proxy", "#inventory")],
    root: stage.root,
    route(next) {
      stage.show(next.args[0] === "config" ? "config" : "monitor", next);
      view.title = stage.title();
      return true;
    },
    update({ snapshot }) {
      const output = snapshot?.output;
      if (!output) return;
      hero.update(output);
      switching.update(output);
      if (output.tunnel) {
        tunnel.update(output.tunnel); setup.update(output.tunnel);
        routes.update(output.tunnel.routes, "Thêm proxy và gửi yêu cầu để mở đường ra.", output.tunnel.routes.length ? null : link("Danh sách proxy", "#inventory"), output.tunnel.routes.length ? null : { icon: "link", title: "Chưa có đường ra nào" });
      }
      errors.update(allErrors(output));
    },
    destroy() { settings.destroy(); stage.destroy(); },
  };
  view.route(route);
  return view;
}
