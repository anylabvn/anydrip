import { h, button } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { pane, link } from "../lib/pane.js";
import { num, ratio, until } from "../lib/format.js";
import { badge } from "../lib/labels.js";
import { createMetric, createPill } from "../lib/cards.js";
import { hashFor } from "../shell/routes.js";
import { createStage } from "../lib/stage.js";
import { api } from "../lib/api.js";
import { every } from "../lib/poll.js";
import { settingsPane } from "./shared.js";

const SOURCES_MS = 5000;
const inventory = (query) => hashFor("inventory", [], query);

// The top row: the pool balance at a glance, one card per number an operator acts on.
function createHero() {
  const usable = createMetric("Dùng được", "#inventory", { spark: "usable", bar: true, icon: "shield", sparkFormat: num });
  const deficit = createMetric("Còn thiếu", "#inventory", { icon: "alert" });
  const demand = createMetric("Nhóm cần", "#fleets", { icon: "fleets" });
  const checking = createMetric("Đang kiểm tra", null, { icon: "activity" });
  const speed = createMetric("Kiểm tra mỗi phút", null, { icon: "gauge" });
  const known = createMetric("Tổng đã biết", null, { icon: "inventory" });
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
  // Pools say what a proxy is good for, not only whether it answered: alive reaches the
  // internet, quota is an exit the AI service already answered through, cooling waits for the
  // quota to reset, and blocked is an abuse block it will not come back from soon.
  const pools = createTable({
    key: (row) => row.id, label: "Theo pool",
    columns: [
      { id: "name", label: "Pool", min: 150, get: (row) => ({ text: row.name, title: row.title }) },
      { id: "count", label: "Số proxy", width: 80, num: true, get: (row) => num(row.count) },
      { id: "note", label: "Ghi chú", min: 100, get: (row) => ({ text: row.note || "—", tone: row.tone }) },
    ],
  });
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
  async function readSources() {
    try {
      const { sources: rows } = await api("sources", { action: "list" });
      sources.update(rows, "Thêm nguồn để AnyDrip tự tải proxy theo chu kỳ hoặc bằng tay.", rows.length ? null : link("Thêm nguồn", "#sources"), rows.length ? null : { icon: "sources", title: "Chưa có nguồn proxy" });
    } catch (error) {
      if (!error.offline) sources.update([], "Không đọc được: " + error.message, [button("Thử lại", readSources), link("Mở Nguồn proxy", "#sources")], { icon: "alertCircle", title: "Không đọc được nguồn proxy", tone: "error" });
    }
  }
  const stopSources = every(5000, readSources);
  let view;
  const stage = createStage({
    page: "supply", title: "Cung cấp proxy", area: "proxy",
    onTitle: (title) => { view.title = title; setTitle(title); },
    monitor: h("div", { class: "hop-page" },
      h("p", { class: "page-note" }, "Proxy được cấp theo nhu cầu của các nhóm cộng phần dự phòng. Khi thiếu, AnyDrip tự tải nguồn và kiểm tra; biểu đồ theo thời gian ở mục Biểu đồ."),
      hero.root,
      h("div", { class: "columns three" }, pane("Theo pool", {}, pools.root), pane("Theo trạng thái", {}, states.root), pane("Theo loại", {}, protocols.root)),
      h("div", { class: "columns two grow" }, pane("Theo nguồn", { links: [link("Sửa nguồn", "#sources")] }, sources.root), settings.root)),
  });
  view = {
    title: "Cung cấp proxy",
    links: [link("Danh sách proxy", "#inventory"), link("Nguồn proxy", "#sources")],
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
      const emptyLook = supply.total ? null : { icon: "shield", title: "Chưa có proxy nào" };
      const emptyAction = supply.total ? null : [link("Thêm nguồn proxy", "#sources"), link("Nhập proxy", "#inventory")];
      const p = supply.pools || {};
      const back = p.nextRecoverAt ? until(p.nextRecoverAt * 1000) : null;
      pools.update([
        { id: "alive", name: "Sống", title: "Kiểm tra kết nối đạt: dùng được cho lưu lượng", count: p.alive || 0 },
        { id: "quota", name: "Có quota", title: "AI service đã trả lời qua proxy này: ưu tiên ghép vào nhóm", count: p.quota || 0, note: "ưu tiên", tone: "ok" },
        { id: "cooling", name: "Chờ quota", title: "Bị 429, chờ sang ngày UTC mới thì kiểm tra lại", count: p.cooling || 0, note: back ? "hồi lại " + back : null, tone: "warn" },
        { id: "blocked", name: "Bị chặn", title: "403 abuse: cách ly dài hạn", count: p.blocked || 0, note: back ? "mở lại " + back : null, tone: "error" },
      ]);
      states.update(Object.entries(supply.byState || {}).map(([state, count]) => ({ state, count, total: supply.total })),
        "Thêm nguồn proxy hoặc nhập tay để bắt đầu thống kê.", emptyAction, emptyLook);
      protocols.update(Object.entries(supply.byProtocol || {}).map(([id, total]) => ({ id, total, usable: supply.usableByProtocol?.[id] ?? 0 })),
        "Thêm nguồn proxy hoặc nhập tay để bắt đầu thống kê.", emptyAction, emptyLook);
    },
    destroy() { stopSources(); settings.destroy(); stage.destroy(); },
  };
  view.route(route);
  return view;
}
