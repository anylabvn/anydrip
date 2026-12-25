import { h } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { createFacts, latencyRows } from "../lib/facts.js";
import { pane, link } from "../lib/pane.js";
import { ms, num, ratio, until } from "../lib/format.js";
import { label } from "../lib/labels.js";
import { api } from "../lib/api.js";
import { directory, findMember, memberName } from "../lib/directory.js";
import { every } from "../lib/poll.js";
import { configHref, fleetHref } from "../shell/routes.js";
import { routerState } from "../shell/statusbar.js";
import { errorsPane, settingsPane } from "./shared.js";

// Content of 9Router changes rarely, so it is read less often than the counters.
const CATALOG_MS = 10000;
const ownerCell = (fleet) => (fleet ? { text: "AnyDrip", href: fleetHref(fleet) } : { text: "9Router", tone: "muted" });
const entryName = (model) => (typeof model === "string" ? model : model?.model || model?.id || "");
const memberOf = (model) => findMember(entryName(model).split("/")[0]);

export function mount() {
  const state = createFacts([
    ["Trạng thái", (router) => routerState(router)],
    ["Phiên bản", (router) => router.version],
    ["Đang xử lý", (router) => num(router.active), (router) => (router.limit == null ? null : "giới hạn " + num(router.limit))],
    ["Đã gửi sang", (router) => num(router.totals?.attempts)],
    ["Thành công", (router) => num(router.totals?.ok), (router) => ratio(router.totals?.ok, router.totals?.attempts)],
    ["Lỗi", (router) => ({ text: num(router.totals?.failed), tone: router.totals?.failed ? "error" : null }), (router) => ratio(router.totals?.failed, router.totals?.attempts)],
  ], "9Router");
  const latency = createFacts(latencyRows((router) => router.latency, ms), "Thời gian trả lời");
  const errors = errorsPane("Lỗi", { area: "request", level: "error" });
  const settings = settingsPane("router");
  let readAt = 0;
  const circuits = createTable({
    key: (row) => row.scope, label: "Đang tạm ngừng gửi", empty: "Không có gì đang bị tạm ngừng.",
    columns: [
      { id: "scope", label: "Provider", min: 150, get: (row) => memberName(row.scope.replace(/^provider:/, "")) },
      { id: "status", label: "HTTP", width: 56, num: true, get: (row) => row.status || null },
      { id: "until", label: "Gửi lại", width: 90, num: true, get: (row) => until(readAt + row.blockedMs) },
    ],
  });
  const lists = {
    combos: createTable({
      key: (row) => row.name, label: "Combo", empty: "9Router chưa có combo nào.", sort: { id: "name", dir: "asc" },
      columns: [
        { id: "name", label: "Combo", width: 160, get: (row) => row.name, sort: (row) => row.name },
        { id: "strategy", label: "Cách chọn", width: 170, get: (row) => label("strategy", row.strategy) },
        { id: "count", label: "Số mục", width: 64, num: true, get: (row) => num(row.models?.length), sort: (row) => row.models?.length },
        { id: "models", label: "Gồm", min: 200, get: (row) => row.models?.map((model) => memberOf(model)?.name || entryName(model)).join(", ") },
        { id: "owner", label: "Tạo bởi", width: 76, get: (row) => ownerCell(row.models?.map(memberOf).find(Boolean)?.fleet) },
      ],
    }),
    providers: createTable({
      key: (row) => row.id, label: "Kết nối", empty: "9Router chưa có kết nối nào.", sort: { id: "name", dir: "asc" },
      columns: [
        { id: "name", label: "Tên", min: 170, get: (row) => directory.byConnection.get(row.id)?.name || row.name || row.id, sort: (row) => row.name },
        { id: "type", label: "Loại", width: 170, get: (row) => row.type, sort: (row) => row.type },
        { id: "enabled", label: "Bật", width: 60, get: (row) => (row.isActive === false ? { text: "Không", tone: "muted" } : { text: "Có", tone: "ok" }) },
        { id: "test", label: "Kiểm tra gần nhất", width: 130, get: (row) => row.testStatus || { text: "Chưa có", tone: "muted" } },
        { id: "owner", label: "Tạo bởi", width: 76, get: (row) => ownerCell(directory.byConnection.get(row.id)?.fleet) },
      ],
    }),
  };
  async function readList(name, load) {
    try {
      lists[name].update(await load());
    } catch (error) {
      if (!error.offline) lists[name].update([], "Không đọc được: " + error.message);
    }
  }
  const readCatalog = () => Promise.all([
    readList("combos", async () => {
      const [{ combos }, { routing = {} }] = await Promise.all([api("router", { action: "combos" }), api("router", { action: "status" })]);
      return combos.map((combo) => ({ ...combo, strategy: routing.comboStrategies?.[combo.name]?.fallbackStrategy || routing.comboStrategy }));
    }),
    readList("providers", async () => {
      const { nodes, connections } = await api("router", { action: "providers" });
      const types = new Map(nodes.map((node) => [node.id, node.type]));
      return connections.map((row) => ({ ...row, type: types.get(row.provider) || row.provider }));
    }),
  ]);
  const stop = every(CATALOG_MS, readCatalog);
  return {
    title: "9Router",
    links: [link("Cấu hình 9Router", configHref("router")), link("Bật, tắt, cập nhật", "#system")],
    root: h("div", { class: "hop-page" },
      h("div", { class: "columns three" }, pane("9Router", {}, state.root), pane("Thời gian trả lời", {}, latency.root), errors.root),
      h("div", { class: "split" }, h("div", { class: "stack" }, pane("Combo", {}, lists.combos.root), pane("Kết nối tới provider", {}, lists.providers.root)),
        h("div", { class: "side" }, pane("Đang tạm ngừng gửi", {}, circuits.root), settings.root))),
    update({ snapshot }) {
      const router = snapshot?.router;
      if (!router) return;
      state.update(router);
      latency.update(router);
      errors.update(router.errors);
      readAt = snapshot.at;
      circuits.update(router.circuits);
    },
    destroy() { stop(); settings.destroy(); },
  };
}
