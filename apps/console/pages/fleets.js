import { h, setText } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { pane, link } from "../lib/pane.js";
import { until } from "../lib/format.js";
import { badge, label } from "../lib/labels.js";
import { directory, onDirectory, readDirectory } from "../lib/directory.js";
import { fleetHref } from "../shell/routes.js";
import { draft } from "../config/draft.js";
import { createDetail, reasonText } from "./fleet-detail.js";
import { createFleetForm } from "./fleet-form.js";

const blank = { text: "\u00a0", title: "" };

export function mount({ route, setTitle }) {
  let args = route.args, form = null;
  const list = createTable({
    key: (row) => row.id, label: "Nhóm provider", empty: "Đang đọc.", onOpen: (row) => (location.hash = fleetHref(row.id)),
    columns: [
      { id: "name", label: "Nhóm", width: 130, get: (row) => ({ text: row.name, href: fleetHref(row.id) }), sort: (row) => row.name },
      { id: "phase", label: "Trạng thái", width: 124, get: (row) => badge("phase", row.phase), sort: (row) => row.phase },
      { id: "ready", label: "Sẵn sàng", width: 74, num: true, get: (row) => row.ready + " / " + row.desired, sort: (row) => row.ready },
      { id: "combo", label: "Combo", width: 130, get: (row) => row.combo.name, sort: (row) => row.combo.name },
      { id: "models", label: "Mô hình", width: 160, get: (row) => row.upstream.models.join(", ") },
      { id: "mode", label: "Cách dùng proxy", width: 190, get: (row) => label("proxyMode", row.proxy.mode) },
      { id: "reason", label: "Lý do và việc cần làm", min: 220, get: (row) => (row.reason ? reasonText(row.reason) : blank) },
      { id: "next", label: "Thử lại", width: 92, num: true, get: (row) => (row.nextAttemptAt ? until(row.nextAttemptAt) : blank) },
    ],
  });
  const message = h("p", { class: "empty" });
  const detail = createDetail(readDirectory, message);
  const listView = h("div", { class: "fleets" }, pane("Các nhóm", { className: "fleet-list" }, list.root), detail.root);
  const root = h("div", { class: "full" });
  const create = link("Tạo nhóm", "#fleets/new");
  create.className = "button primary";
  const view = { title: "Nhóm provider", root, actions: [create] };

  function show() {
    const { fleets, problem } = directory;
    const [id, mode] = args;
    const editing = id === "new" || mode === "edit";
    const current = fleets?.find((fleet) => fleet.id === id);
    if (editing && draft.ready && (id === "new" || current)) {
      if (!form) {
        form = createFleetForm(id === "new" ? null : current, (saved) => { readDirectory(); location.hash = fleetHref(saved.id); });
        root.replaceChildren(form.root);
      }
      create.hidden = true;
      view.title = id === "new" ? "Tạo nhóm" : "Sửa nhóm " + current.name;
      return setTitle(view.title);
    }
    form = null;
    if (root.firstChild !== listView) root.replaceChildren(listView);
    create.hidden = false;
    view.title = "Nhóm provider";
    setTitle(view.title);
    list.update(fleets, problem || (fleets ? "Chưa có nhóm nào. Chọn Tạo nhóm, nhập số lượng và combo, AnyDrip làm phần còn lại." : "Đang đọc."));
    const shown = current || (id ? null : fleets?.[0]);
    list.select(shown?.id);
    detail.root.hidden = !fleets?.length && (!id || editing);
    setText(message, fleets && !editing ? "Không tìm thấy nhóm này. Có thể nhóm đã bị xóa." : problem || "Đang đọc.");
    detail.update(editing ? null : shown || null);
  }
  const refresh = () => { if (!form) show(); };
  const stops = [onDirectory(refresh), draft.subscribe(refresh)];
  view.route = (next) => { args = next.args; form = null; show(); return true; };
  view.destroy = () => stops.forEach((stop) => stop());
  show();
  return view;
}
