import { h, button, setText } from "../lib/dom.js";
import { fold, readable } from "../lib/format.js";
import { confirmAction } from "../lib/dialog.js";
import { draft, loadSettings } from "../config/draft.js";
import { createEditor } from "../config/editors.js";
import { reviewAndSave } from "../config/changes.js";
import { describe, rangeText, zeroMeaning } from "../config/validate.js";
import { configHref } from "../shell/routes.js";
import { link, emptyState } from "../lib/pane.js";

let serial = 0;

// Folds one character at a time so a match in the folded text maps back to the original label.
function foldMap(text) {
  let out = "", map = [];
  for (let index = 0; index < text.length; index++) {
    const folded = fold(text[index]);
    for (let part = 0; part < folded.length; part++) { out += folded[part]; map.push(index); }
  }
  map.push(text.length);
  return { out, map };
}
function markWords(text, words) {
  if (!words.length) return [text];
  const { out, map } = foldMap(text);
  const ranges = [];
  for (const word of words) {
    let from = 0;
    while (word && (from = out.indexOf(word, from)) !== -1) {
      ranges.push([map[from], map[from + word.length - 1] + 1]);
      from += word.length;
    }
  }
  if (!ranges.length) return [text];
  ranges.sort((a, b) => a[0] - b[0]);
  const merged = [];
  for (const range of ranges) {
    const last = merged.at(-1);
    if (last && range[0] <= last[1]) last[1] = Math.max(last[1], range[1]);
    else merged.push([...range]);
  }
  const nodes = [];
  let cursor = 0;
  for (const [start, end] of merged) {
    if (start > cursor) nodes.push(text.slice(cursor, start));
    nodes.push(h("mark", { class: "hit" }, text.slice(start, end)));
    cursor = end;
  }
  if (cursor < text.length) nodes.push(text.slice(cursor));
  return nodes;
}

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

function createRow(spec, words) {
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
  const name = h("span", { class: "name", title: spec.label + " (" + spec.key + ")", onclick: () => field.focus() }, markWords(spec.label, words));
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
      if (error) field.setAttribute("aria-errormessage", problem.id);
      else field.removeAttribute("aria-errormessage");
    },
  };
}

// One configuration view: the settings of a single stage (area) or, without an area, every setting.
// Groups render as FOC402-style fieldset boxes, two columns of label-left, control-right rows.
export function createConfigView({ area: fixedArea = null, onTitle } = {}) {
  const filters = { text: "", modified: false, advanced: false };
  let area = fixedArea, rows = [], shown = "", errors = new Map(), pendingRoute = null, lastTitle = "";
  let groupMetas = [], navItems = new Map(), summaryShape = "";

  const search = h("input", {
    type: "search", placeholder: fixedArea ? "Tìm trong thông số" : "Tìm trong mọi thông số",
    "aria-label": fixedArea ? "Tìm trong thông số" : "Tìm trong mọi thông số", value: filters.text,
    oninput: () => { filters.text = search.value; build(); },
    onkeydown: (event) => {
      if (event.key === "Enter") { event.preventDefault(); rows[0]?.field.focus(); }
      else if (event.key === "Escape" && search.value) { event.preventDefault(); event.stopPropagation(); filters.text = search.value = ""; build(); }
    },
  });
  const toggle = (name, text) => {
    const box = h("input", { type: "checkbox", checked: filters[name], onchange: () => { filters[name] = box.checked; build(); } });
    return { box, node: h("label", { class: "check" }, box, text) };
  };
  const modified = toggle("modified", "Chỉ mục khác mặc định hoặc đã sửa");
  const advanced = toggle("advanced", "Hiện cả mục nâng cao");
  const count = h("span", { class: "note" });
  const body = h("div", { class: "params", tabindex: "-1" });
  const nav = h("div", { class: "config-nav", role: "group", "aria-label": "Nhóm thông số" });
  const errorSummary = h("div", { class: "error-summary", role: "alert", hidden: true });
  const summary = h("span", { class: "save-status", role: "status", "aria-live": "polite" });
  const save = button("Xem và ghi", async () => { if (errors.size) return jumpToError(); await reviewAndSave(); }, { class: "primary" });
  const discard = button("Bỏ mọi thay đổi", async () => {
    const count = draft.changes().length;
    if (await confirmAction("Bỏ mọi thay đổi", "Các giá trị đã sửa nhưng chưa ghi sẽ mất.", "Bỏ thay đổi", true, {
      details: [count + " thông số sẽ trở về giá trị đang dùng.", "Không có gì được ghi vào cấu hình."],
    })) draft.clear();
  });
  const hint = h("span", { class: "save-hint", "aria-hidden": "true" }, h("kbd", null, "Ctrl"), h("kbd", null, "S"));
  const bar = h("div", { class: "save-bar" }, summary, hint, discard, save);
  const root = h("div", { class: "config" },
    h("div", { class: "toolbar" }, search, modified.node, advanced.node, count,
      h("span", { class: "note" }, "Nhấn / để tìm nhanh. Mũi tên lên, xuống đổi giá trị số. Dấu ? mở giải thích.")),
    nav, errorSummary, body, bar);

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
    groupMetas = [];
    navItems = new Map();
    const words = fold(filters.text).split(/\s+/).filter(Boolean);
    const wide = !!filters.text || filters.modified;
    const total = area ? draft.schema.settings.filter((spec) => draft.areaOf(spec.key) === area).length : draft.schema.settings.length;
    const sections = draft.schema.groups.map((group) => {
      if (area && group.area !== area) return null;
      const all = draft.schema.settings.filter((spec) => spec.group === group.id);
      const own = all.filter(visible).map((spec) => createRow(spec, words));
      const hidden = all.filter((spec) => !visible(spec) && spec.advanced).length;
      if (!own.length && wide) return null;
      rows.push(...own);
      const areaTitle = draft.schema.areas.find((item) => item.id === group.area)?.title;
      const reveal = !wide && hidden > 0 && button("Hiện " + hidden + " mục nâng cao", () => { filters.advanced = advanced.box.checked = true; build(); }, { class: "reveal" });
      const matchBadge = h("span", { class: "group-match", hidden: true });
      const dirtyBadge = h("span", { class: "group-dirty", hidden: true });
      const revertGroup = button("Hoàn tác nhóm", () => draft.revertMany(all.filter((spec) => draft.isEdited(spec.key)).map((spec) => spec.key)), { class: "link-button group-revert", hidden: true, title: "Trả các mục đã sửa trong nhóm về giá trị đang dùng" });
      groupMetas.push({ specs: all, shown: own.length, matchBadge, dirtyBadge, revertGroup });
      return h("fieldset", { class: "group-card", id: "group-" + group.id },
        h("legend", null, (!area ? areaTitle + " / " : "") + group.title),
        h("div", { class: "group-head" },
          group.description ? h("p", { class: "group-note" }, group.description) : h("span", { class: "group-note" }),
          h("span", { class: "group-meta" }, matchBadge, dirtyBadge, revertGroup)),
        own.length ? h("div", { class: "param-columns" }, own.map((row) => row.node)) : null,
        reveal || null);
    }).filter(Boolean);
    shown = shape();
    setText(count, rows.length + " / " + total + " thông số" + (filters.text.trim() ? " khớp" : ""));
    const groups = draft.schema.groups.filter((group) => (!area || group.area === area) && draft.schema.settings.some((spec) => spec.group === group.id && visible(spec)));
    nav.hidden = wide || groups.length < 2;
    nav.replaceChildren(...groups.map((group) => {
      const badge = h("span", { class: "nav-dirty", hidden: true });
      navItems.set(group.id, { badge, specs: draft.schema.settings.filter((spec) => spec.group === group.id) });
      return button([group.title, badge], () => body.querySelector("#" + CSS.escape("group-" + group.id))?.scrollIntoView({ block: "start", behavior: "smooth" }));
    }));
    const emptyAction = filters.text
      ? button("Xóa tìm kiếm", () => { filters.text = search.value = ""; build(); })
      : filters.modified ? button("Bỏ lọc khác mặc định", () => { filters.modified = modified.box.checked = false; build(); }) : null;
    body.replaceChildren(sections.length ? h("div", { class: "param-groups" }, sections)
      : emptyState({
        icon: filters.text ? "search" : "sliders",
        title: filters.text ? "Không có thông số nào khớp" : "Mọi thông số đang ở giá trị mặc định",
        text: filters.text ? "Thử từ khóa khác, hoặc xóa tìm kiếm để xem mọi thông số." : "Không có mục nào khác mặc định hoặc đã sửa. Bỏ bộ lọc để xem toàn bộ thông số.",
        actions: emptyAction ? [emptyAction] : [],
      }));
    refreshRows();
  }
  // The page is rebuilt only when the area, filters or schema change, never while typing a value.
  const shape = () => [area, filters.text, filters.modified, filters.advanced, draft.ready].join("|");
  function renderErrorSummary() {
    const entries = [...errors.entries()];
    const next = entries.map(([key, message]) => key + ":" + message).join("|");
    if (next === summaryShape) return;
    summaryShape = next;
    errorSummary.hidden = !entries.length;
    if (!entries.length) { errorSummary.replaceChildren(); return; }
    errorSummary.replaceChildren(
      h("h3", null, "Có " + entries.length + " thông số cần sửa"),
      h("ul", { class: "error-summary-list" }, entries.map(([key, message]) => {
        const spec = draft.spec(key);
        return h("li", null, button((spec?.label || key) + ": " + message, () => reveal(key), { class: "link-button" }));
      })));
  }
  function refreshRows() {
    errors = draft.errors();
    rows.forEach((row) => row.refresh(errors));
    renderErrorSummary();
    for (const meta of groupMetas) {
      const edited = meta.specs.filter((spec) => draft.isEdited(spec.key)).length;
      meta.dirtyBadge.hidden = !edited;
      setText(meta.dirtyBadge, edited + " thay đổi");
      meta.revertGroup.hidden = !edited;
      const searching = !!filters.text.trim();
      meta.matchBadge.hidden = !searching;
      if (searching) setText(meta.matchBadge, meta.shown + " khớp");
    }
    for (const item of navItems.values()) {
      const edited = item.specs.filter((spec) => draft.isEdited(spec.key)).length;
      item.badge.hidden = !edited;
      setText(item.badge, String(edited));
    }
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
  function reveal(key) {
    if (jumpTo(key)) return true;
    if (area && draft.areaOf(key) !== area) { location.hash = configHref(draft.areaOf(key), { key }); return false; }
    filters.text = search.value = "";
    filters.modified = modified.box.checked = false;
    filters.advanced = advanced.box.checked = true;
    build();
    if (!jumpTo(key)) location.hash = configHref(draft.areaOf(key), { key });
    return true;
  }
  function jumpToError() {
    const [key] = errors.keys();
    if (key) reveal(key);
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
  // "/" jumps to the search box while this view is the active pane; the listener removes itself once gone.
  const onKey = (event) => {
    if (!root.isConnected) { document.removeEventListener("keydown", onKey, true); return; }
    if (root.hidden || !root.closest(".pane-box")?.classList.contains("active") || document.querySelector("dialog[open]")) return;
    const typing = /^(INPUT|TEXTAREA|SELECT)$/.test(event.target?.tagName) || event.target?.isContentEditable;
    if (event.key === "/" && !typing && !event.ctrlKey && !event.metaKey && !event.altKey) {
      event.preventDefault();
      search.focus();
      search.select();
    }
  };
  document.addEventListener("keydown", onKey, true);
  const stop = draft.subscribe(refresh);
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
    destroy() { stop(); document.removeEventListener("keydown", onKey, true); },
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
    links: [link("Bộ giá trị và JSON", "#presets")],
    root: view.root,
    route(next) { view.route(next); page.title = view.title(); return true; },
    destroy: () => view.destroy(),
  };
  view.route(route);
  page.title = view.title();
  return page;
}
