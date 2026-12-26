import { h, reorder, setText } from "./dom.js";
import { patchCell } from "./cell.js";

const collator = new Intl.Collator("vi", { numeric: true });
function compare(a, b) {
  if (a == null || b == null) return a == null ? (b == null ? 0 : 1) : -1;
  return typeof a === "number" && typeof b === "number" ? a - b : collator.compare(a, b);
}

const names = (column, role) => [role, column.wide && "wide-only", column.wrap && "wrap"].filter(Boolean).join(" ") || null;

// columns: {id, label, width, num, wide (only on wide screens), wrap (text may take two lines), get(row), sort(row), make(row, current), refresh(node, row), title}
// make builds a control once per row; current() returns the latest data of that row.
// onSort switches to server-side ordering.
export function createTable({ columns, key, label, empty = "Không có dòng nào.", onOpen, sort, onSort, rowClass }) {
  const rows = new Map();
  let data = [], order = sort || null, selected = null;
  const headers = columns.map((column) => {
    const sortable = column.sort || (onSort && column.sortKey);
    const content = sortable
      ? h("button", { type: "button", class: "sort", onclick: () => toggle(column) }, column.label)
      : column.label;
    return h("th", { scope: "col", class: names(column, column.num && "num"), title: column.title }, content);
  });
  const body = h("tbody");
  const message = h("p", { class: "empty", hidden: true });
  const cols = columns.map((column) => {
    const node = h("col", { class: names(column) });
    if (column.width) node.style.width = column.width + "px";
    return node;
  });
  const table = h("table", { class: "grid", "aria-label": label },
    h("colgroup", null, cols), h("thead", null, h("tr", null, headers)), body);
  table.style.minWidth = columns.filter((column) => !column.wide).reduce((sum, column) => sum + (column.width || column.min || 160), 0) + "px";
  const root = h("div", { class: "table-wrap" }, table, message);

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
    entry.node = h("tr", onOpen ? { tabindex: "0", "data-key": id } : { "data-key": id }, entry.cells);
    if (onOpen) {
      entry.node.addEventListener("click", (event) => {
        if (!event.target.closest("a,button,input,select,label") && !String(getSelection())) onOpen(entry.row);
      });
      entry.node.addEventListener("keydown", (event) => {
        if (event.target !== entry.node) return;
        if (event.key === "Enter") onOpen(entry.row);
        else if (event.key === "ArrowDown") entry.node.nextElementSibling?.focus();
        else if (event.key === "ArrowUp") entry.node.previousElementSibling?.focus();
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
    message.hidden = nodes.length > 0;
  }
  showOrder();
  return {
    root,
    update(next, emptyText = empty) {
      data = next || [];
      setText(message, emptyText);
      render();
    },
    select(id) {
      const next = id == null ? null : String(id);
      if (next === selected) return;
      selected = next;
      render();
      rows.get(selected)?.node.scrollIntoView({ block: "nearest" });
    },
  };
}
