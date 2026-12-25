import { h, button, setText } from "../lib/dom.js";
import { fold, readable } from "../lib/format.js";
import { confirmAction } from "../lib/dialog.js";
import { draft, loadSettings } from "../config/draft.js";
import { createEditor } from "../config/editors.js";
import { reviewAndSave } from "../config/changes.js";
import { describe, display, rangeText, zeroMeaning } from "../config/validate.js";
import { hashFor } from "../shell/routes.js";

const filters = { text: "", modified: false, advanced: false };

function createRow(spec, onFocus) {
  const editor = createEditor(spec, (value) => draft.set(spec.key, value));
  const field = editor.focus || editor.node;
  const mark = h("td", { class: "mark" });
  const problem = h("div", { class: "field-error", id: "error-" + spec.key, hidden: true });
  const undo = button("Hoàn tác", () => draft.revert(spec.key), { title: "Trở lại giá trị đang dùng" });
  const reset = button("Về mặc định", () => draft.set(spec.key, spec.default), { title: "Đặt về " + describe(spec, spec.default) });
  const equal = h("b"), zero = h("b");
  field.setAttribute("aria-label", spec.label);
  field.setAttribute("aria-describedby", problem.id);
  const node = h("tr", { "data-key": spec.key }, mark,
    h("th", { scope: "row", title: spec.label }, spec.label), h("td", { class: "editor", colspan: spec.unit ? null : "2" }, editor.node, problem), spec.unit && h("td", { class: "unit" }, spec.unit, equal),
    h("td", { class: "default", title: describe(spec, spec.default) }, display(spec, spec.default)),
    h("td", { class: "about", title: spec.description }, h("span", { class: "row-actions" }, undo, reset), zero, spec.description));
  node.addEventListener("focusin", () => onFocus(spec, node));
  node.addEventListener("click", () => onFocus(spec, node));
  return {
    node, field, spec,
    refresh(errors) {
      const edited = draft.isEdited(spec.key), custom = !draft.isDefault(spec.key), error = errors.get(spec.key);
      const current = draft.current(spec.key), equivalent = readable(current, spec.unit), meaning = zeroMeaning(spec, current);
      editor.show(current);
      setText(equal, equivalent ? " = " + equivalent : "");
      setText(zero, meaning ? (current === 0 ? "0: " : "") + meaning + ". " : "");
      setText(mark, edited ? "●" : custom ? "○" : "");
      mark.title = edited ? "Đã sửa, chưa ghi" : custom ? "Khác mặc định" : "";
      node.className = [edited ? "edited" : "", error ? "invalid" : ""].join(" ").trim();
      undo.hidden = !edited;
      reset.hidden = edited || !custom;
      problem.hidden = !error;
      setText(problem, error || "");
      field.toggleAttribute("aria-invalid", !!error);
    },
  };
}

export function mount({ route, setTitle }) {
  let area = route.args[0] || null, rows = [], shown = "", errors = new Map(), pendingRoute = route;
  const view = { title: "Cấu hình" };
  if (route.query.get("view") === "changed") filters.modified = true;

  const search = h("input", { type: "search", placeholder: "Tìm trong mọi thông số", "aria-label": "Tìm trong mọi thông số", value: filters.text, oninput: () => { filters.text = search.value; build(); } });
  const toggle = (name, text) => {
    const box = h("input", { type: "checkbox", checked: filters[name], onchange: () => { filters[name] = box.checked; build(); } });
    return { box, node: h("label", { class: "check" }, box, text) };
  };
  const modified = toggle("modified", "Chỉ mục khác mặc định hoặc đã sửa");
  const advanced = toggle("advanced", "Hiện cả mục nâng cao");
  const count = h("span", { class: "note" });
  const body = h("div", { class: "params", tabindex: "-1" });
  const help = h("aside", { class: "param-help", "aria-live": "polite" });
  const summary = h("span");
  const save = button("Xem và ghi", async () => { if (errors.size) return jumpToError(); await reviewAndSave(); }, { class: "primary" });
  const discard = button("Bỏ mọi thay đổi", async () => {
    if (await confirmAction("Bỏ mọi thay đổi", "Các giá trị đã sửa nhưng chưa ghi sẽ mất.", "Bỏ thay đổi")) draft.clear();
  });
  const bar = h("div", { class: "save-bar" }, summary, discard, save);
  view.root = h("div", { class: "config" }, h("div", { class: "toolbar" }, search, modified.node, advanced.node, count), body, help, bar);

  function visible(spec) {
    const words = fold(filters.text).split(/\s+/).filter(Boolean);
    if (words.length) {
      const text = fold([spec.label, spec.description, spec.key, spec.unit].join(" "));
      return words.every((word) => text.includes(word));
    }
    if (filters.modified) return draft.isEdited(spec.key) || !draft.isDefault(spec.key);
    return (!area || draft.areaOf(spec.key) === area) && (filters.advanced || !spec.advanced || draft.isEdited(spec.key));
  }
  function build() {
    if (!draft.ready) return body.replaceChildren(h("p", { class: "empty" }, "Đang đọc thông số."));
    rows = [];
    const wide = filters.text || filters.modified || !area;
    const sections = draft.schema.groups.map((group) => {
      const own = draft.schema.settings.filter((spec) => spec.group === group.id && visible(spec)).map((spec) => createRow(spec, explain));
      const hidden = draft.schema.settings.filter((spec) => spec.group === group.id && !visible(spec) && spec.advanced).length;
      if (!own.length && (wide || group.area !== area)) return null;
      rows.push(...own);
      const areaTitle = draft.schema.areas.find((item) => item.id === group.area)?.title;
      return h("tbody", { id: "group-" + group.id }, h("tr", { class: "group" }, h("th", { colspan: "6", scope: "rowgroup" },
        (wide ? areaTitle + " / " : "") + group.title, h("small", null, group.description), !wide && hidden > 0 && button("Hiện " + hidden + " mục nâng cao", () => { filters.advanced = advanced.box.checked = true; build(); }, { class: "more" }))), own.map((row) => row.node));
    }).filter(Boolean);
    shown = shape();
    setText(count, rows.length + " / " + draft.schema.settings.length + " thông số");
    help.replaceChildren(h("span", { class: "note" }, "Chọn một thông số để xem phạm vi và ý nghĩa. Mũi tên lên, xuống đổi giá trị số."));
    body.replaceChildren(sections.length ? h("table", { class: "grid param-table" },
      h("thead", null, h("tr", null, ["", "Thông số", "Giá trị", "Đơn vị", "Mặc định", "Tác dụng"].map((text) => h("th", { scope: "col" }, text)))), sections)
      : h("p", { class: "empty" }, filters.text ? "Không có thông số nào khớp." : "Mọi thông số đang ở giá trị mặc định."));
    refreshRows();
  }
  // The table is rebuilt only when the page, filters or schema change, never while typing a value.
  const shape = () => [area, filters.text, filters.modified, filters.advanced, draft.ready].join("|");
  function refreshRows() {
    errors = draft.errors();
    rows.forEach((row) => row.refresh(errors));
    const changes = draft.changes().length;
    bar.classList.toggle("active", changes > 0);
    setText(summary, !changes ? "Không có thay đổi chưa ghi." : changes + " thông số chưa ghi" + (errors.size ? ", " + errors.size + " chỗ cần sửa" : "") + ".");
    save.disabled = discard.disabled = !changes;
    save.textContent = errors.size ? "Tới chỗ cần sửa" : "Xem và ghi";
  }
  function explain(spec, node) {
    body.querySelector("tr.current")?.classList.remove("current");
    node.classList.add("current");
    const facts = [rangeText(spec) && "Phạm vi: " + rangeText(spec) + ".", spec.zero && (spec.type === "integer" ? "Đặt 0: " + spec.zero : spec.zero), spec.restart && "Cần khởi động lại AnyDrip."].filter(Boolean);
    const chosen = spec.options?.filter((option) => option.description);
    help.replaceChildren(h("b", null, spec.label), " " + spec.description + " ", h("span", { class: "note" }, facts.join(" ")),
      chosen ? h("div", { class: "note" }, chosen.map((option) => option.label + ": " + option.description).join(" ")) : "", h("code", null, spec.key));
  }
  function jumpTo(key) {
    const row = rows.find((item) => item.spec.key === key);
    row?.node.scrollIntoView({ block: "center" });
    row?.field.focus();
    return !!row;
  }
  function jumpToError() {
    const [key] = errors.keys();
    if (jumpTo(key)) return;
    filters.text = search.value = "";
    filters.modified = modified.box.checked = false;
    filters.advanced = advanced.box.checked = true;
    location.hash = hashFor("config", [draft.areaOf(key)], { key });
  }
  function follow(next) {
    const key = next.query.get("key"), group = next.query.get("group");
    if (key && draft.spec(key)?.advanced && !filters.advanced) { filters.advanced = advanced.box.checked = true; build(); }
    if (key) jumpTo(key);
    else if (group) body.querySelector("#" + CSS.escape("group-" + group))?.scrollIntoView({ block: "start" });
  }
  function refresh() {
    if (shown !== shape()) build();
    else refreshRows();
    if (draft.ready && pendingRoute) {
      setTitle(view.title = title());
      const target = pendingRoute;
      pendingRoute = null;
      requestAnimationFrame(() => follow(target));
    }
  }
  const title = () => "Cấu hình" + (area && draft.schema ? ": " + (draft.schema.areas.find((item) => item.id === area)?.title || area) : "");
  view.title = title();
  view.route = (next) => {
    area = next.args[0] || null;
    view.title = title();
    filters.modified = modified.box.checked = next.query.get("view") === "changed";
    filters.text = search.value = "";
    pendingRoute = next;
    refresh();
    return true;
  };
  view.destroy = draft.subscribe(refresh);
  build();
  if (draft.ready) { loadSettings(true).catch(() => {}); refresh(); }
  return view;
}
