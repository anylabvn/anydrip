import { h, button, setText } from "../lib/dom.js";
import { fold, readable } from "../lib/format.js";
import { confirmAction } from "../lib/dialog.js";
import { draft, loadSettings } from "../config/draft.js";
import { createEditor } from "../config/editors.js";
import { reviewAndSave } from "../config/changes.js";
import { describe, rangeText, zeroMeaning } from "../config/validate.js";
import { configHref } from "../shell/routes.js";

let serial = 0;

// What the expanded line of a parameter says: range, the meaning of zero, the default and the key.
function helpOf(spec) {
  const facts = [
    rangeText(spec) && "Phạm vi: " + rangeText(spec) + ".",
    spec.zero && (spec.type === "integer" ? "Đặt 0: " + spec.zero : spec.zero),
    "Mặc định: " + describe(spec, spec.default) + ".",
    spec.restart && "Cần khởi động lại AnyDrip.",
  ].filter(Boolean);
  const chosen = spec.options?.filter((option) => option.description);
  return [
    h("p", null, spec.description),
    h("p", null, facts.join(" ")),
    chosen && h("p", null, chosen.map((option) => option.label + ": " + option.description).join(" ")),
    h("p", null, "Áp dụng ngay khi ghi.", h("code", null, spec.key)),
  ].filter(Boolean);
}

function createRow(spec) {
  const id = "param-" + ++serial;
  const editor = createEditor(spec, (value) => draft.set(spec.key, value));
  const field = editor.focus || editor.node;
  const mark = h("span", { class: "mark", "aria-hidden": "true" });
  const equal = h("b");
  const unit = h("span", { class: "unit" }, spec.unit || null, equal);
  const about = h("div", { class: "about", title: spec.description });
  const problem = h("div", { class: "field-error", id: id + "-error", hidden: true });
  const more = h("div", { class: "more", id: id + "-more", hidden: true });
  const undo = button("Hoàn tác", () => draft.revert(spec.key), { title: "Trở lại giá trị đang dùng" });
  const reset = button("Về mặc định", () => draft.set(spec.key, spec.default), { title: "Đặt về " + describe(spec, spec.default) });
  const expand = button("?", () => {
    more.hidden = !more.hidden;
    expand.setAttribute("aria-expanded", String(!more.hidden));
  }, { class: "expand", "aria-expanded": "false", "aria-controls": more.id, title: "Xem phạm vi và mặc định" });
  const name = h("span", { class: "name", title: spec.label + " (" + spec.key + ")", onclick: () => field.focus() }, spec.label);
  field.setAttribute("aria-label", spec.label);
  field.setAttribute("aria-describedby", [problem.id, more.id].join(" "));
  const node = h("div", { class: "param", "data-key": spec.key },
    h("div", { class: "line" }, mark,
      h("div", { class: "info" }, name, about),
      h("div", { class: "editor" }, editor.node, unit),
      h("span", { class: "row-actions" }, undo, reset),
      expand),
    problem, more);
  more.replaceChildren(...helpOf(spec));
  node.addEventListener("focusin", () => node.classList.add("current"));
  node.addEventListener("focusout", () => node.classList.remove("current"));
  return {
    node, field, spec,
    refresh(errors) {
      const edited = draft.isEdited(spec.key), custom = !draft.isDefault(spec.key), error = errors.get(spec.key);
      const current = draft.current(spec.key), equivalent = readable(current, spec.unit), meaning = zeroMeaning(spec, current);
      editor.show(current);
      setText(equal, equivalent ? " = " + equivalent : "");
      unit.hidden = !spec.unit && !equivalent;
      setText(about, [
        edited && "Đang dùng " + describe(spec, draft.saved(spec.key)) + ".",
        meaning && (current === 0 ? "0: " : "") + meaning + (/[.!]$/.test(meaning) ? "" : "."),
      ].filter(Boolean).join(" "));
      about.hidden = !about.textContent;
      setText(mark, edited ? "●" : custom ? "○" : "");
      mark.title = edited ? "Đã sửa, chưa ghi" : custom ? "Khác mặc định" : "";
      node.classList.toggle("edited", edited);
      node.classList.toggle("invalid", !!error);
      undo.hidden = !edited;
      reset.hidden = edited || !custom;
      problem.hidden = !error;
      setText(problem, error || "");
      field.toggleAttribute("aria-invalid", !!error);
    },
  };
}

// One configuration view: the settings of a single stage (area) or, without an area, every setting.
// Groups render as FOC402-style fieldset boxes, two columns of label-left, control-right rows.
export function createConfigView({ area: fixedArea = null, onTitle } = {}) {
  const filters = { text: "", modified: false, advanced: false };
  let area = fixedArea, rows = [], shown = "", errors = new Map(), pendingRoute = null, lastTitle = "";

  const search = h("input", {
    type: "search", placeholder: fixedArea ? "Tìm trong thông số" : "Tìm trong mọi thông số",
    "aria-label": fixedArea ? "Tìm trong thông số" : "Tìm trong mọi thông số", value: filters.text,
    oninput: () => { filters.text = search.value; build(); },
    onkeydown: (event) => { if (event.key === "Enter") { event.preventDefault(); rows[0]?.field.focus(); } },
  });
  const toggle = (name, text) => {
    const box = h("input", { type: "checkbox", checked: filters[name], onchange: () => { filters[name] = box.checked; build(); } });
    return { box, node: h("label", { class: "check" }, box, text) };
  };
  const modified = toggle("modified", "Chỉ mục khác mặc định hoặc đã sửa");
  const advanced = toggle("advanced", "Hiện cả mục nâng cao");
  const count = h("span", { class: "note" });
  const body = h("div", { class: "params", tabindex: "-1" });
  const summary = h("span");
  const save = button("Xem và ghi", async () => { if (errors.size) return jumpToError(); await reviewAndSave(); }, { class: "primary" });
  const discard = button("Bỏ mọi thay đổi", async () => {
    if (await confirmAction("Bỏ mọi thay đổi", "Các giá trị đã sửa nhưng chưa ghi sẽ mất.", "Bỏ thay đổi")) draft.clear();
  });
  const bar = h("div", { class: "save-bar" }, summary, discard, save);
  const root = h("div", { class: "config" },
    h("div", { class: "toolbar" }, search, modified.node, advanced.node, count,
      h("span", { class: "note" }, "Mũi tên lên, xuống đổi giá trị số. Dấu ? mở giải thích.")),
    body, bar);

  function visible(spec) {
    if (area && draft.areaOf(spec.key) !== area) return false;
    const words = fold(filters.text).split(/\s+/).filter(Boolean);
    if (words.length) {
      const text = fold([spec.label, spec.description, spec.key, spec.unit].join(" "));
      return words.every((word) => text.includes(word));
    }
    if (filters.modified) return draft.isEdited(spec.key) || !draft.isDefault(spec.key);
    return filters.advanced || !spec.advanced || draft.isEdited(spec.key);
  }
  function build() {
    if (!draft.ready) return body.replaceChildren(h("p", { class: "empty" }, "Đang đọc thông số."));
    rows = [];
    const wide = !!filters.text || filters.modified;
    const total = area ? draft.schema.settings.filter((spec) => draft.areaOf(spec.key) === area).length : draft.schema.settings.length;
    const sections = draft.schema.groups.map((group) => {
      if (area && group.area !== area) return null;
      const all = draft.schema.settings.filter((spec) => spec.group === group.id);
      const own = all.filter(visible).map((spec) => createRow(spec));
      const hidden = all.filter((spec) => !visible(spec) && spec.advanced).length;
      if (!own.length && wide) return null;
      rows.push(...own);
      const areaTitle = draft.schema.areas.find((item) => item.id === group.area)?.title;
      const reveal = !wide && hidden > 0 && button("Hiện " + hidden + " mục nâng cao", () => { filters.advanced = advanced.box.checked = true; build(); }, { class: "reveal" });
      return h("fieldset", { class: "group-card", id: "group-" + group.id },
        h("legend", null, (!area ? areaTitle + " / " : "") + group.title),
        group.description ? h("p", { class: "group-note" }, group.description) : null,
        own.length ? h("div", { class: "param-columns" }, own.map((row) => row.node)) : null,
        reveal || null);
    }).filter(Boolean);
    shown = shape();
    setText(count, rows.length + " / " + total + " thông số");
    body.replaceChildren(sections.length ? h("div", { class: "param-groups" }, sections)
      : h("p", { class: "empty" }, filters.text ? "Không có thông số nào khớp." : "Mọi thông số đang ở giá trị mặc định."));
    refreshRows();
  }
  // The page is rebuilt only when the area, filters or schema change, never while typing a value.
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
  function jumpTo(key) {
    const row = rows.find((item) => item.spec.key === key);
    row?.node.scrollIntoView({ block: "center" });
    row?.field.focus();
    return !!row;
  }
  function jumpToError() {
    const [key] = errors.keys();
    if (jumpTo(key)) return;
    if (area && draft.areaOf(key) !== area) { location.hash = configHref(draft.areaOf(key), { key }); return; }
    filters.text = search.value = "";
    filters.modified = modified.box.checked = false;
    filters.advanced = advanced.box.checked = true;
    build();
    if (!jumpTo(key)) location.hash = configHref(draft.areaOf(key), { key });
  }
  function follow(next) {
    const key = next.query.get("key"), group = next.query.get("group");
    if (key && draft.spec(key)?.advanced && !filters.advanced) { filters.advanced = advanced.box.checked = true; build(); }
    if (key) jumpTo(key);
    else if (group) body.querySelector("#" + CSS.escape("group-" + group))?.scrollIntoView({ block: "start" });
  }
  const title = () => "Cấu hình" + (area && draft.schema ? ": " + (draft.schema.areas.find((item) => item.id === area)?.title || area) : "");
  function notifyTitle() {
    const next = title();
    if (next === lastTitle) return;
    lastTitle = next;
    onTitle?.(next);
  }
  function refresh() {
    if (shown !== shape()) build();
    else refreshRows();
    notifyTitle();
    if (draft.ready && pendingRoute) {
      const target = pendingRoute;
      pendingRoute = null;
      requestAnimationFrame(() => follow(target));
    }
  }
  const view = {
    root,
    title,
    route(next) {
      if (!fixedArea) area = next.args[0] || null;
      filters.modified = modified.box.checked = next.query.get("view") === "changed";
      if (!fixedArea || next.query.get("key") || next.query.get("group")) filters.text = search.value = "";
      pendingRoute = next;
      refresh();
      return true;
    },
    refresh,
    destroy: draft.subscribe(refresh),
  };
  build();
  if (draft.ready) { loadSettings(true).catch(() => {}); refresh(); }
  return view;
}

export function mount({ route, setTitle }) {
  let page;
  const view = createConfigView({ onTitle: (title) => { if (page) { page.title = title; setTitle(title); } } });
  page = {
    title: "Cấu hình",
    root: view.root,
    route(next) { view.route(next); page.title = view.title(); return true; },
    destroy: () => view.destroy(),
  };
  view.route(route);
  page.title = view.title();
  return page;
}
