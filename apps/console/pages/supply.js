import { h } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { createFacts } from "../lib/facts.js";
import { pane, link } from "../lib/pane.js";
import { num, ratio } from "../lib/format.js";
import { api } from "../lib/api.js";
import { every } from "../lib/poll.js";
import { badge } from "../lib/labels.js";
import { configHref, hashFor } from "../shell/routes.js";
import { chartGroup, settingsPane } from "./shared.js";

const SOURCES_MS = 5000;
const inventory = (query) => hashFor("inventory", [], query);

export function mount() {
  const balance = createFacts([
    ["Các nhóm cần", (supply) => num(Math.max(0, supply.demand - supply.reserve))],
    ["Dự phòng", (supply) => num(supply.reserve), (supply) => (supply.demand ? null : "chỉ tính khi có nhóm")],
    ["Tổng cần", (supply) => num(supply.demand)],
    ["Dùng được", (supply) => ({ text: num(supply.usable), tone: supply.deficit > 0 ? "warn" : "ok" })],
    ["Còn thiếu", (supply) => ({ text: num(supply.deficit), tone: supply.deficit > 0 ? "error" : null }), (supply) => (supply.deficit > 0 ? "đang tự tìm thêm" : "đủ")],
  ], "Cần và có");
  const work = createFacts([
    ["Đang kiểm tra", (supply) => num(supply.checking)],
    ["Đã kiểm tra mỗi phút", (supply) => num(supply.rates?.checkedPerMinute)],
    ["Tổng đã biết", (supply) => num(supply.total)],
  ], "Tốc độ kiểm tra");
  const states = createTable({
    key: (row) => row.state, label: "Theo trạng thái", sort: { id: "count", dir: "desc" },
    columns: [
      { id: "state", label: "Trạng thái", min: 130, get: (row) => ({ ...badge("proxy", row.state), href: inventory({ state: row.state }) }) },
      { id: "count", label: "Số proxy", width: 80, num: true, get: (row) => num(row.count), sort: (row) => row.count },
      { id: "share", label: "Tỷ lệ", width: 64, num: true, get: (row) => ratio(row.count, row.total) },
    ],
  });
  const protocols = createTable({
    key: (row) => row.id, label: "Theo loại", sort: { id: "total", dir: "desc" },
    columns: [
      { id: "name", label: "Loại", min: 130, get: (row) => ({ text: row.id.toUpperCase(), href: inventory({ protocol: row.id }) }), sort: (row) => row.id },
      { id: "total", label: "Đã biết", width: 80, num: true, get: (row) => num(row.total), sort: (row) => row.total },
      { id: "usable", label: "Dùng được", width: 80, num: true, get: (row) => num(row.usable), sort: (row) => row.usable },
    ],
  });
  const sources = createTable({
    key: (row) => row.name, label: "Theo nguồn", empty: "Chưa có nguồn nào.", sort: { id: "usable", dir: "desc" },
    columns: [
      { id: "name", label: "Nguồn", min: 110, get: (row) => ({ text: row.name, href: inventory({ source: row.name }) }), sort: (row) => row.name },
      { id: "held", label: "Đang giữ", width: 66, num: true, get: (row) => num(row.yield.held), sort: (row) => row.yield.held },
      { id: "usable", label: "Dùng được", width: 78, num: true, get: (row) => num(row.yield.usable), sort: (row) => row.yield.usable },
      { id: "share", label: "Tỷ lệ đạt", width: 70, num: true, get: (row) => ratio(row.yield.passed, row.yield.checked) },
    ],
  });
  const stop = every(SOURCES_MS, async () => sources.update((await api("sources", { action: "list" })).sources));
  const charts = chartGroup(["usable"], "one");
  const settings = settingsPane("proxy");
  return {
    title: "Cung cấp proxy",
    links: [link("Cấu hình proxy", configHref("proxy"))],
    root: h("div", { class: "hop-page" },
      h("div", { class: "columns three" }, pane("Cần và có", {}, balance.root), pane("Tốc độ kiểm tra", {}, work.root), pane("Theo trạng thái", {}, states.root)),
      charts.root,
      h("div", { class: "columns three grow" }, pane("Theo nguồn", { links: [link("Sửa nguồn", "#sources")] }, sources.root), pane("Theo loại", {}, protocols.root), settings.root)),
    update({ snapshot }) {
      const supply = snapshot?.supply;
      if (!supply) return;
      balance.update(supply);
      work.update(supply);
      states.update(Object.entries(supply.byState || {}).map(([state, count]) => ({ state, count, total: supply.total })));
      protocols.update(Object.entries(supply.byProtocol || {}).map(([id, total]) => ({ id, total, usable: supply.usableByProtocol?.[id] ?? 0 })));
      charts.update(snapshot.series);
    },
    destroy() { stop(); charts.destroy(); settings.destroy(); },
  };
}
