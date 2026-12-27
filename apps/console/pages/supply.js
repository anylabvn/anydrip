import { h } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { pane, link } from "../lib/pane.js";
import { num, ratio } from "../lib/format.js";
import { badge } from "../lib/labels.js";
import { createMetric, createPill } from "../lib/cards.js";
import { hashFor } from "../shell/routes.js";
import { createStage } from "../lib/stage.js";
import { settingsPane } from "./shared.js";

const SOURCES_MS = 5000;
const inventory = (query) => hashFor("inventory", [], query);

// The top row: the pool balance at a glance, one card per number an operator acts on.
function createHero() {
  const usable = createMetric("Dùng được", "#inventory", { spark: "usable", bar: true });
  const deficit = createMetric("Còn thiếu", "#inventory");
  const demand = createMetric("Nhóm cần", "#fleets");
  const checking = createMetric("Đang kiểm tra");
  const speed = createMetric("Kiểm tra mỗi phút");
  const known = createMetric("Tổng đã biết");
  const statePill = createPill("Proxy");
  return {
    root: h("div", { class: "hero" }, h("div", { class: "pills" }, statePill.node), h("div", { class: "cards" }, usable.node, deficit.node, demand.node, checking.node, speed.node, known.node)),
    update({ supply, series }) {
      if (!supply) return;
      statePill.set(supply.deficit > 0 ? { text: "Thiếu " + num(supply.deficit), tone: "warn" } : { text: "Đủ", tone: "ok" });
      usable.set(num(supply.usable), "cần " + num(supply.demand) + (supply.deficit > 0 ? ", thiếu " + num(supply.deficit) : ""), supply.deficit > 0 ? "warn" : "ok");
      usable.setBar(supply.usable || 0, supply.demand || 1, "dùng được " + num(supply.usable) + " / cần " + num(supply.demand), supply.deficit > 0 ? "warn" : "ok");
      usable.sparkline(series);
      deficit.set(num(supply.deficit), supply.deficit > 0 ? "đang tự tìm thêm" : "đủ", supply.deficit > 0 ? "error" : "ok");
      demand.set(num(supply.demand), "dự phòng " + num(supply.reserve), "ok");
      checking.set(num(supply.checking), "trong " + num(supply.total) + " proxy đã biết", "ok");
      speed.set(num(supply.rates?.checkedPerMinute), "", "ok");
      known.set(num(supply.total), "", "ok");
    },
  };
}

export function mount({ route, setTitle }) {
  const hero = createHero();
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
      { id: "usable", label: "Dùng được", width: 86, num: true, get: (row) => num(row.usable), sort: (row) => row.usable },
    ],
  });
  const sources = createTable({
    key: (row) => row.name, label: "Theo nguồn", empty: "Chưa có nguồn nào.", sort: { id: "usable", dir: "desc" },
    columns: [
      { id: "name", label: "Nguồn", min: 110, get: (row) => ({ text: row.name, href: inventory({ source: row.name }) }), sort: (row) => row.name },
      { id: "held", label: "Đang giữ", width: 78, num: true, get: (row) => num(row.yield.held), sort: (row) => row.yield.held },
      { id: "usable", label: "Dùng được", width: 88, num: true, get: (row) => num(row.yield.usable), sort: (row) => row.yield.usable },
      { id: "share", label: "Tỷ lệ đạt", width: 74, num: true, get: (row) => ratio(row.yield.passed, row.yield.checked) },
    ],
  });
  const settings = settingsPane("proxy");
  let view;
  const stage = createStage({
    page: "supply", title: "Cung cấp proxy", area: "proxy",
    onTitle: (title) => { view.title = title; setTitle(title); },
    monitor: h("div", { class: "hop-page" },
      hero.root,
      h("p", { class: "page-note" }, "Proxy được cấp theo nhu cầu của các nhóm cộng phần dự phòng. Khi thiếu, AnyDrip tự tải nguồn và kiểm tra; biểu đồ theo thời gian ở mục Biểu đồ."),
      h("div", { class: "columns two" }, pane("Theo trạng thái", {}, states.root), pane("Theo loại", {}, protocols.root)),
      h("div", { class: "columns two grow" }, pane("Theo nguồn", { links: [link("Sửa nguồn", "#sources")] }, sources.root), settings.root)),
  });
  view = {
    title: "Cung cấp proxy",
    root: stage.root,
    route(next) {
      stage.show(next.args[0] === "config" ? "config" : "monitor", next);
      view.title = stage.title();
      return true;
    },
    update({ snapshot }) {
      const supply = snapshot?.supply;
      if (!supply) return;
      hero.update({ supply, series: snapshot.series });
      states.update(Object.entries(supply.byState || {}).map(([state, count]) => ({ state, count, total: supply.total })));
      protocols.update(Object.entries(supply.byProtocol || {}).map(([id, total]) => ({ id, total, usable: supply.usableByProtocol?.[id] ?? 0 })));
    },
    destroy() { settings.destroy(); stage.destroy(); },
  };
  view.route(route);
  return view;
}
