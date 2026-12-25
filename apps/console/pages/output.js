import { h } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { createFacts, latencyRows } from "../lib/facts.js";
import { pane, link } from "../lib/pane.js";
import { directory, proxyAddress, proxyCell } from "../lib/directory.js";
import { ago, bytes, fullTime, ms, num, ofLimit, ratio, until } from "../lib/format.js";
import { badge, errorText } from "../lib/labels.js";
import { configHref, fleetHref } from "../shell/routes.js";
import { chartGroup, errorsPane, settingsPane } from "./shared.js";

const member = (row) => {
  const found = directory.byProxy.get(proxyAddress(row.proxy));
  return found && { text: found.name, href: fleetHref(found.fleet) };
};
const failed = (value) => ({ text: num(value), tone: value ? "error" : null });

export function mount() {
  const tunnel = createFacts([
    ["Đang mở", (item) => ofLimit(item.active, item.limit)],
    ["9Router yêu cầu", (item) => num(item.totals?.requests)],
    ["Mở được", (item) => num(item.totals?.opened), (item) => ratio(item.totals?.opened, item.totals?.requests)],
    ["Không mở được", (item) => failed(item.totals?.failed), (item) => ratio(item.totals?.failed, item.totals?.requests)],
    ["Bị từ chối", (item) => num(item.totals?.rejected)],
    ["Mở sẵn", (item) => num(item.warm?.ready), (item) => item.warm && "cần " + num(item.warm.target) + ", đang mở " + num(item.warm.pending)],
  ], "Kết nối qua proxy");
  const setup = createFacts(latencyRows((item) => item.setup, ms), "Thời gian mở kết nối");
  const http = createFacts([
    ["Đang chạy", (item) => ofLimit(item.active, item.limit)],
    ["Đã gửi", (item) => num(item.totals?.attempts)],
    ["Lỗi", (item) => failed(item.totals?.failed), (item) => ratio(item.totals?.failed, item.totals?.attempts)],
    ["Bị từ chối", (item) => num(item.totals?.rejected)],
    ["Đã hủy", (item) => num(item.totals?.cancelled)],
    ["p50 / p95", (item) => (item.latency ? ms(item.latency.p50Ms) + " / " + ms(item.latency.p95Ms) : null)],
  ], "HTTP tới dịch vụ AI");
  const routes = createTable({
    key: (row) => row.target + "|" + row.proxy, label: "Đường ra", empty: "Chưa có đường ra nào được dùng.", sort: { id: "active", dir: "desc" },
    columns: [
      { id: "target", label: "Đích", min: 146, get: (row) => ({ text: row.target, mono: true }), sort: (row) => row.target },
      { id: "proxy", label: "Qua proxy", width: 158, get: (row) => (row.proxy ? proxyCell(row.proxy) : { text: "Không qua proxy", tone: "warn" }), sort: (row) => row.proxy },
      { id: "member", label: "Provider", width: 96, get: (row) => member(row) || { text: "Không thuộc nhóm", tone: "muted" }, sort: (row) => member(row)?.text },
      { id: "state", label: "Trạng thái", width: 96, get: (row) => (row.blockedUntil ? { text: "Nghỉ " + until(row.blockedUntil).replace("sau ", ""), tone: "warn" } : badge("route", row.state)), sort: (row) => row.state },
      { id: "active", label: "Đang mở", width: 70, num: true, get: (row) => num(row.inFlight), sort: (row) => row.inFlight },
      { id: "opened", label: "Nối được", width: 68, num: true, get: (row) => num(row.connected), sort: (row) => row.connected },
      { id: "failed", label: "Hỏng", width: 54, num: true, get: (row) => failed(row.failed), sort: (row) => row.failed },
      { id: "setup", label: "Thời gian nối", width: 86, num: true, get: (row) => ms(row.ewmaMs), sort: (row) => row.ewmaMs },
      { id: "up", label: "Gửi", width: 68, num: true, get: (row) => bytes(row.bytesUp), sort: (row) => row.bytesUp },
      { id: "down", label: "Nhận", width: 68, num: true, get: (row) => bytes(row.bytesDown), sort: (row) => row.bytesDown },
      { id: "error", label: "Lỗi gần nhất", width: 134, get: (row) => (row.lastError ? { text: errorText(row.lastError), tone: "error", title: row.lastError } : { text: "Không có", tone: "muted" }) },
      { id: "last", label: "Lần cuối", width: 96, num: true, get: (row) => ({ text: ago(row.lastAt), title: fullTime(row.lastAt) }), sort: (row) => row.lastAt },
    ],
  });
  const errors = errorsPane("Lỗi", { area: "tunnel" });
  const settings = settingsPane("output");
  const charts = chartGroup(["rates", "usable"], "two");
  // Both output parts count their own errors; the same code in both becomes one row.
  const allErrors = ({ http, tunnel }) => {
    const merged = new Map();
    for (const row of [...(http?.errors || []), ...(tunnel?.errors || [])]) {
      const known = merged.get(row.code);
      merged.set(row.code, known ? { code: row.code, count: known.count + row.count, lastAt: Math.max(known.lastAt, row.lastAt) } : row);
    }
    return [...merged.values()];
  };
  return {
    title: "Relay đầu ra",
    links: [link("Cấu hình đầu ra", configHref("output"))],
    root: h("div", { class: "hop-page" },
      h("div", { class: "columns three" }, pane("Kết nối qua proxy", {}, tunnel.root), pane("Thời gian mở kết nối", {}, setup.root), pane("HTTP tới dịch vụ AI", {}, http.root)),
      charts.root, pane("Đường ra", { links: [link("Danh sách proxy", "#inventory")], className: "grow" }, routes.root),
      h("div", { class: "columns two low" }, errors.root, settings.root)),
    update({ snapshot }) {
      const output = snapshot?.output;
      if (!output) return;
      if (output.tunnel) { tunnel.update(output.tunnel); setup.update(output.tunnel); routes.update(output.tunnel.routes); }
      if (output.http) http.update(output.http);
      errors.update(allErrors(output));
      charts.update(snapshot.series);
    },
    destroy() { charts.destroy(); settings.destroy(); },
  };
}
