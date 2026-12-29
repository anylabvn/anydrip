import { h, button } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { createFacts, latencyRows } from "../lib/facts.js";
import { pane, link } from "../lib/pane.js";
import { ms, num, ratio, until } from "../lib/format.js";
import { label } from "../lib/labels.js";
import { api } from "../lib/api.js";
import { directory, findMember, memberName } from "../lib/directory.js";
import { every } from "../lib/poll.js";
import { createPill, createMetric } from "../lib/cards.js";
import { fleetHref } from "../shell/routes.js";
import { createStage } from "../lib/stage.js";
import { createSection } from "../lib/section.js";
import { routerState } from "../shell/statusbar.js";
import { errorsPane, settingsPane } from "./shared.js";

// Content of 9Router changes rarely, so it is read less often than the counters.
const CATALOG_MS = 10000;
const ownerCell = (fleet) => (fleet ? { text: "AnyDrip", href: fleetHref(fleet) } : { text: "9Router", tone: "muted" });

// The at-a-glance row: router state and its counters of the moment.
function createHero() {
  const statePill = createPill("9Router");
  const active = createMetric("Đang xử lý", "#router", { bar: true, icon: "activity" });
  const sent = createMetric("Đã gửi sang", "#router", { icon: "arrowUpRight" });
  const ok = createMetric("Thành công", "#router", { icon: "checkCircle" });
  const errors = createMetric("Lỗi", "#router", { icon: "alert" });
  const latency = createMetric("p95 trả lời", "#requests", { icon: "gauge" });
  const version = createMetric("Phiên bản", "#system", { icon: "server" });
  const cards = [active, sent, ok, errors, latency, version];
  return {
    root: h("div", { class: "hero" },
      h("div", { class: "pills" }, statePill.node),
      h("div", { class: "cards" }, cards.map((card) => card.node))),
    update(router) {
      statePill.set(routerState(router));
      active.set(num(router.active) + (router.limit != null ? " / " + router.limit : ""), "", "ok");
      active.setBar(router.active || 0, router.limit || 1, "đang xử lý " + num(router.active) + " / " + num(router.limit));
      sent.set(num(router.totals?.attempts), "", "ok");
      ok.set(num(router.totals?.ok), ratio(router.totals?.ok, router.totals?.attempts), "ok");
      const failed = router.totals?.failed || 0;
      errors.set(num(failed), ratio(failed, router.totals?.attempts), failed ? "error" : "ok");
      latency.set(ms(router.latency?.p95Ms) || "—", "", "ok");
      version.set(router.version || "—", "", "ok");
    },
  };
}

export function mount({ route, setTitle }) {
  const hero = createHero();
  const latency = createFacts(latencyRows((router) => router.latency, ms), "Thời gian trả lời");
  const errors = errorsPane("Lỗi", { area: "request", level: "error" });
  const settings = settingsPane("router");
  let readAt = 0;
  const circuits = createTable({
    key: (row) => row.scope, label: "Đang tạm ngừng gửi", empty: "Không có gì đang bị tạm ngừng. 9Router đang gửi bình thường.",
    columns: [
      { id: "scope", label: "Provider", min: 150, get: (row) => memberName(row.scope.replace(/^provider:/, "")) },
      { id: "status", label: "HTTP", width: 56, num: true, get: (row) => row.status || null },
      { id: "until", label: "Gửi lại", width: 90, num: true, get: (row) => until(readAt + row.blockedMs) },
    ],
  });
  const lists = {
    providers: createTable({
      key: (row) => row.id, label: "Kết nối", empty: "9Router chưa có kết nối nào.", sort: { id: "name", dir: "asc" },
      columns: [
        { id: "name", label: "Tên", min: 170, get: (row) => row.name || row.id, sort: (row) => row.name },
        { id: "type", label: "Loại", width: 170, get: (row) => row.type, sort: (row) => row.type },
        { id: "enabled", label: "Bật", width: 60, get: (row) => (row.isActive === false ? { text: "Không", tone: "muted" } : { text: "Có", tone: "ok" }) },
        { id: "test", label: "Kiểm tra gần nhất", width: 130, get: (row) => row.testStatus || { text: "Chưa có", tone: "muted" } },
        { id: "owner", label: "Tạo bởi", width: 76, get: (row) => ownerCell(directory.byName.get(row.name)?.id) },
      ],
    }),
  };
  async function readCatalog() {
    try {
      const { nodes, connections } = await api("router", { action: "providers" });
      const types = new Map(nodes.map((node) => [node.id, node.type]));
      const rows = connections.map((row) => ({ ...row, type: types.get(row.provider) || row.provider }));
      lists.providers.update(rows, "Tạo nhóm provider để AnyDrip khai báo kết nối trong 9Router.", rows.length ? null : [link("Tạo nhóm", "#fleets/new"), link("Mở Ứng dụng và 9Router", "#system")], rows.length ? null : { icon: "router", title: "Chưa có kết nối nào" });
    } catch (error) {
      if (!error.offline) lists.providers.update([], "Không đọc được: " + error.message, [button("Thử lại", readCatalog), link("Mở Ứng dụng và 9Router", "#system")], { icon: "alertCircle", title: "Không đọc được kết nối 9Router", tone: "error" });
    }
  }
  const stop = every(CATALOG_MS, readCatalog);
  let view;
  const stage = createStage({
    page: "router", title: "9Router", area: "router",
    onTitle: (title) => { view.title = title; setTitle(title); },
    monitor: h("div", { class: "hop-page" },
      h("p", { class: "page-note" }, "9Router nhận yêu cầu từ relay đầu vào và chuyển tới provider. Số liệu tính từ lúc khởi động; biểu đồ theo thời gian ở mục Biểu đồ."),
      hero.root,
      createSection("Thời gian trả lời", {}, latency.root).root,
      h("div", { class: "split" }, h("div", { class: "stack" }, pane("Kết nối tới provider", {}, lists.providers.root)),
        h("div", { class: "side" }, errors.root, pane("Đang tạm ngừng gửi", {}, circuits.root), settings.root))),
  });
  view = {
    title: "9Router",
    links: [link("Relay đầu vào", "#input"), link("Relay đầu ra", "#output"), link("Bật, tắt, cập nhật", "#system")],
    root: stage.root,
    route(next) {
      stage.show(next.args[0] === "config" ? "config" : "monitor", next);
      view.title = stage.title();
      return true;
    },
    update({ snapshot }) {
      const router = snapshot?.router;
      if (!router) return;
      hero.update(router);
      latency.update(router);
      errors.update(router.errors);
      readAt = snapshot.at;
      circuits.update(router.circuits, "Không có gì đang bị tạm ngừng. 9Router đang gửi bình thường.", null, router.circuits?.length ? null : { icon: "checkCircle", title: "Không có gì đang tạm ngừng", tone: "ok" });
    },
    destroy() { stop(); settings.destroy(); stage.destroy(); },
  };
  view.route(route);
  return view;
}
