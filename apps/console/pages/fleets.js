import { h, setText } from "../lib/dom.js";
import { num } from "../lib/format.js";
import { createTable } from "../lib/table.js";
import { retryCell } from "../lib/cell.js";
import { pane, link } from "../lib/pane.js";
import { badge, label } from "../lib/labels.js";
import { directory, onDirectory, readDirectory } from "../lib/directory.js";
import { fleetHref } from "../shell/routes.js";
import { createTabs } from "../lib/tabs.js";
import { createPill } from "../lib/cards.js";
import { createConfigView } from "./config.js";
import { draft } from "../config/draft.js";
import { createDetail, reasonText } from "./fleet-detail.js";
import { createFleetForm } from "./fleet-form.js";

const blank = { text: "\u00a0", title: "" };

export function mount({ route, setTitle }) {
  let args = route.args, query = route.query, form = null, onConfig = false, view;
  const list = createTable({
    key: (row) => row.id, label: "Nhóm provider", empty: "Đang đọc.", onOpen: (row) => (location.hash = fleetHref(row.id)),
    columns: [
      { id: "name", label: "Nhóm", width: 110, get: (row) => ({ text: row.name, href: fleetHref(row.id) }), sort: (row) => row.name },
      { id: "phase", label: "Trạng thái", width: 112, get: (row) => badge("phase", row.phase), sort: (row) => row.phase },
      { id: "pool", label: "Cỡ pool", width: 72, num: true, get: (row) => num(row.desired), sort: (row) => row.desired },
      { id: "ready", label: "Sẵn sàng", width: 78, num: true, get: (row) => row.ready + " / " + row.desired, sort: (row) => row.ready },
      { id: "provider", label: "Provider", width: 110, get: (row) => row.provider.name, sort: (row) => row.provider.name },
      { id: "models", label: "Mô hình", width: 180, get: (row) => ({ text: row.upstream.models.join(", "), title: row.upstream.models.join(", ") }) },
      { id: "mode", label: "Cách dùng proxy", width: 160, get: (row) => ({ text: label("proxyMode", row.proxy.mode), title: label("proxyMode", row.proxy.mode) }) },
      { id: "reason", label: "Lý do và việc cần làm", min: 150, wrap: true, get: (row) => (row.reason ? reasonText(row.reason) : blank) },
      { id: "next", label: "Thử lại", width: 102, num: true, get: (row) => retryCell(row.nextAttemptAt) },
    ],
  });
  const message = h("p", { class: "empty" });
  const detail = createDetail(readDirectory, message);
  const pills = { total: createPill("Nhóm"), ready: createPill("Đủ"), short: createPill("Thiếu"), blocked: createPill("Dừng"), paused: createPill("Tạm dừng") };
  function showPills(fleets) {
    const list = fleets || [], state = (pill, value, tone) => pill.set({ text: num(value), tone: value ? tone : "" });
    state(pills.total, list.length, "");
    state(pills.ready, list.filter((fleet) => fleet.phase === "ready").length, "ok");
    state(pills.short, list.filter((fleet) => ["degraded", "supplying", "provisioning"].includes(fleet.phase)).length, "warn");
    state(pills.blocked, list.filter((fleet) => fleet.phase === "blocked").length, "error");
    state(pills.paused, list.filter((fleet) => fleet.phase === "paused").length, "");
  }
  const listView = h("div", { class: "fleets" },
    h("p", { class: "page-note" }, "Mỗi nhóm giữ một pool provider, mỗi provider có danh tính và proxy riêng. Chọn một nhóm để xem từng provider và lý do khi có sự cố."),
    h("div", { class: "pills" }, pills.total.node, pills.ready.node, pills.short.node, pills.blocked.node, pills.paused.node),
    pane("Các nhóm", { links: [link("Phương án tối ưu", "#optimize")] }, list.root));
  const back = link("← Nhóm provider", "#fleets");
  back.className = "back-link";
  const detailView = h("div", { class: "fleets" }, back, detail.root);
  const panel = h("div", { class: "stage-panel" });
  const tabs = createTabs([
    { id: "list", label: "Các nhóm", href: "#fleets" },
    { id: "config", label: "Cấu hình chung", href: "#fleets/config" },
  ]);
  const config = createConfigView({ area: "fleet", onTitle: (title) => { if (view && onConfig) { view.title = title; setTitle(title); } } });
  const root = h("div", { class: "stage" }, tabs.root, panel, config.root);
  const create = link("Tạo nhóm", "#fleets/new");
  create.className = "button primary";
  view = { title: "Nhóm provider", root, actions: [create] };

  function show() {
    const { fleets, problem } = directory;
    const [id, mode] = args;
    const editing = id === "new" || mode === "edit";
    const current = fleets?.find((fleet) => fleet.id === id);
    const settings = id === "config";
    config.root.hidden = !settings;
    panel.hidden = settings;
    tabs.set(settings ? "config" : "list");
    if (settings) {
      form = null;
      create.hidden = true;
      if (!onConfig) { onConfig = true; config.route({ args: [], query }); }
      view.title = config.title();
      return setTitle(view.title);
    }
    onConfig = false;
    if (editing && draft.ready && (id === "new" || current)) {
      if (!form) {
        form = createFleetForm(id === "new" ? null : current, (saved) => { readDirectory(); location.hash = fleetHref(saved.id); });
        panel.replaceChildren(form.root);
      }
      create.hidden = true;
      view.title = id === "new" ? "Tạo nhóm" : "Sửa nhóm " + current.name;
      return setTitle(view.title);
    }
    form = null;
    create.hidden = false;
    if (id && !editing) {
      create.hidden = true;
      if (panel.firstChild !== detailView) panel.replaceChildren(detailView);
      view.title = current ? "Nhóm " + current.name : "Nhóm provider";
      setTitle(view.title);
      setText(message, fleets && !current ? "Không tìm thấy nhóm này. Có thể nhóm đã bị xóa." : problem || "Đang đọc.");
      detail.update(current || null);
      return;
    }
    if (panel.firstChild !== listView) panel.replaceChildren(listView);
    view.title = "Nhóm provider";
    setTitle(view.title);
    list.update(fleets, problem || (fleets ? "Chưa có nhóm nào. Chọn Tạo nhóm, nhập số lượng, AnyDrip làm phần còn lại." : "Đang đọc."));
    showPills(fleets);
    list.select(null);
  }
  const refresh = () => { if (!form) show(); };
  const stops = [onDirectory(refresh), draft.subscribe(refresh)];
  view.route = (next) => { args = next.args; query = next.query; form = null; if (args[0] === "config") onConfig = false; show(); return true; };
  view.destroy = () => { stops.forEach((stop) => stop()); config.destroy(); };
  show();
  return view;
}
