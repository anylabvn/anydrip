import { h, observeResize, reorder, setText } from "./dom.js";
import { patchCell } from "./cell.js";
import { icon } from "./icons.js";

const collator = new Intl.Collator("vi", { numeric: true });
function compare(a, b) {
  if (a == null || b == null) return a == null ? (b == null ? 0 : 1) : -1;
  return typeof a === "number" && typeof b === "number" ? a - b : collator.compare(a, b);
}

const names = (column, role) => [role, column.wide && "wide-only", column.wrap && "wrap"].filter(Boolean).join(" ") || null;
const NARROW = 980;

// columns: {id, label, width, min, num, wide (only on wide screens), wrap (text may take two lines), get(row), sort(row), make(row, current), refresh(node, row), title}
// make builds a control once per row; current() returns the latest data of that row.
// onSort switches to server-side ordering.
export function createTable({ columns, key, label, empty = "Không có dòng nào.", onOpen, sort, onSort, rowClass, wideAt = NARROW }) {
  const rows = new Map();
  let data = [], order = sort || null, selected = null, narrow = false, tabbable = null;
  const headers = columns.map((column) => {
    const sortable = column.sort || (onSort && column.sortKey);
    const content = sortable
      ? h("button", { type: "button", class: "sort", title: "Sắp xếp theo " + column.label.toLowerCase(), onclick: () => toggle(column) }, column.label)
      : column.label;
    return h("th", { scope: "col", class: names(column, column.num && "num"), title: column.title }, content);
  });
  const body = h("tbody");
  const messageIcon = h("span", { class: "empty-icon", hidden: true });
  const messageTitle = h("b", { class: "empty-title", hidden: true });
  const messageText = h("span", { class: "empty-text" });
  const messageHint = h("span", { class: "empty-hint", hidden: true });
  const messageAction = h("span", { class: "empty-action", hidden: true });
  const message = h("div", { class: "empty", role: "status", hidden: true }, messageIcon, messageTitle, messageText, messageHint, messageAction);
  const cols = columns.map((column) => {
    const node = h("col", { class: names(column) });
    if (column.width) node.style.width = column.width + "px";
    return node;
  });
  const table = h("table", { class: "grid fixed", "aria-label": label },
    h("colgroup", null, cols), h("thead", null, h("tr", null, headers)), body);
  const root = h("div", { class: "table-wrap" }, table, message);
  // Roving tabindex: the table is one tab stop, and arrows move between rows.
  const setTabbable = (id) => {
    tabbable = id;
    for (const [key, entry] of rows) entry.node.tabIndex = key === tabbable ? 0 : -1;
  };
  if (onOpen) body.addEventListener("focusin", (event) => {
    const row = event.target.closest?.("tr[data-key]");
    if (row && row.dataset.key !== tabbable) setTabbable(row.dataset.key);
  });

  // Wide-only columns drop out when the table gets narrow; on wide screens every column grows in proportion
  // so the extra room is shared instead of pooling in the one flexible column.
  function layout() {
    const next = root.clientWidth > 0 && root.clientWidth < wideAt;
    if (next !== narrow) {
      narrow = next;
      table.classList.toggle("narrow", narrow);
    }
    const visible = columns.filter((column) => !(narrow && column.wide));
    const base = visible.map((column) => column.width || column.min || 160);
    const total = base.reduce((sum, value) => sum + value, 0);
    const width = root.clientWidth;
    const scale = width > total ? width / total : 1;
    let at = 0;
    columns.forEach((column, index) => {
      if (narrow && column.wide) { cols[index].style.width = "0px"; return; }
      cols[index].style.width = Math.floor(base[at++] * scale) + "px";
    });
    table.style.minWidth = total + "px";
    root.classList.toggle("scrollable", total > width + 1);
  }
  const stopResize = observeResize(root, layout);
  layout();

  function toggle(column) {
    const id = onSort ? column.sortKey : column.id;
    const flip = order?.id === id ? (order.dir === "asc" ? "desc" : "asc") : column.num ? "desc" : "asc";
    order = { id, dir: flip };
    if (onSort) onSort(order);
    showOrder();
    render();
  }
  function showOrder() {
    columns.forEach((column, index) => {
      const active = order && order.id === (onSort ? column.sortKey : column.id);
      if (active) headers[index].setAttribute("aria-sort", order.dir === "asc" ? "ascending" : "descending");
      else headers[index].removeAttribute("aria-sort");
    });
  }
  function build(id) {
    const entry = { row: null };
    entry.cells = columns.map((column) => h("td", { class: names(column, column.num ? "num" : column.make && "control") }));
    entry.node = h("tr", onOpen ? { tabindex: "-1", "data-key": id } : { "data-key": id }, entry.cells);
    if (onOpen) {
      entry.node.addEventListener("click", (event) => {
        if (!event.target.closest("a,button,input,select,label") && !String(getSelection())) onOpen(entry.row);
      });
      entry.node.addEventListener("keydown", (event) => {
        if (event.target !== entry.node) return;
        if (event.key === "Enter") onOpen(entry.row);
        else if (event.key === "ArrowDown") entry.node.nextElementSibling?.focus();
        else if (event.key === "ArrowUp") entry.node.previousElementSibling?.focus();
        else if (event.key === "Home") body.firstElementChild?.focus();
        else if (event.key === "End") body.lastElementChild?.focus();
        else return;
        event.preventDefault();
      });
    }
    return entry;
  }
  function render() {
    let list = data;
    const column = !onSort && order && columns.find((item) => item.id === order.id);
    if (column) {
      const factor = order.dir === "asc" ? 1 : -1;
      list = data.map((row) => [column.sort(row), row])
        .sort(([a], [b]) => (a == null || b == null ? compare(a, b) : compare(a, b) * factor))
        .map(([, row]) => row);
    }
    const seen = new Set(), nodes = [];
    for (const row of list) {
      const id = String(key(row));
      if (seen.has(id)) continue;
      seen.add(id);
      let entry = rows.get(id);
      if (!entry) rows.set(id, (entry = build(id)));
      entry.row = row;
      columns.forEach((item, index) => {
        const cell = entry.cells[index];
        if (!item.make) return patchCell(cell, item.get(row));
        if (!cell.firstChild) cell.append(item.make(row, () => entry.row));
        item.refresh?.(cell.firstChild, row);
      });
      const name = [id === selected ? "selected" : "", rowClass?.(row) || ""].filter(Boolean).join(" ");
      if (entry.node.className !== name) entry.node.className = name;
      nodes.push(entry.node);
    }
    for (const id of rows.keys()) if (!seen.has(id)) rows.delete(id);
    reorder(body, nodes);
    if (onOpen) {
      if (!tabbable || !seen.has(tabbable)) tabbable = nodes[0]?.dataset.key ?? null;
      for (const [id, entry] of rows) entry.node.tabIndex = id === tabbable ? 0 : -1;
    }
    message.hidden = nodes.length > 0;
  }
  showOrder();
  return {
    root,
    // look: { icon, title, hint, tone } turns the empty row into a full empty state with a heading and an icon.
    update(next, emptyText = empty, emptyAction = null, look = null) {
      data = next || [];
      message.className = "empty" + (look ? " empty-rich" : "") + (look?.tone ? " tone-" + look.tone : "");
      messageIcon.hidden = !look?.icon;
      if (look?.icon) messageIcon.replaceChildren(icon(look.icon, 20));
      messageTitle.hidden = !look?.title;
      setText(messageTitle, look?.title || "");
      setText(messageText, emptyText);
      messageHint.hidden = !look?.hint;
      if (look?.hint) {
        if (typeof look.hint === "string") setText(messageHint, look.hint);
        else messageHint.replaceChildren(look.hint);
      }
      messageAction.replaceChildren(...(emptyAction ? [emptyAction].flat(Infinity) : []));
      messageAction.hidden = !emptyAction;
      render();
    },
    select(id, { scroll = true } = {}) {
      const next = id == null ? null : String(id);
      if (next === selected) return;
      selected = next;
      render();
      if (scroll) rows.get(selected)?.node.scrollIntoView({ block: "nearest" });
    },
    destroy: stopResize,
  };
}
