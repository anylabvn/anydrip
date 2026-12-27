import { h, button } from "../lib/dom.js";
import { withSpin } from "../lib/spin.js";
import { openDialog } from "../lib/dialog.js";
import { checkValue, display, same } from "./validate.js";

const toNumber = (text) => (/^-?\d+$/.test(text.trim()) ? Number(text) : text);

function integerEditor(spec, input) {
  const node = h("input", { type: "text", inputmode: "numeric", class: "num", autocomplete: "off", oninput: () => input(toNumber(node.value)) });
  node.addEventListener("keydown", (event) => {
    const direction = { ArrowUp: 1, ArrowDown: -1 }[event.key];
    const value = toNumber(node.value);
    if (!direction || typeof value !== "number") return;
    event.preventDefault();
    const next = Math.min(spec.max ?? Infinity, Math.max(spec.min ?? -Infinity, value + direction * (event.shiftKey ? 10 : 1)));
    node.value = next;
    input(next);
  });
  return { node: withSpin(node, { min: spec.min ?? -Infinity, max: spec.max ?? Infinity, step: 1 }), focus: node, show: (value) => { if (toNumber(node.value) !== value) node.value = value ?? ""; } };
}
function textEditor(spec, input) {
  const node = h("input", { type: "text", spellcheck: "false", autocomplete: "off", oninput: () => input(node.value) });
  return { node, show: (value) => { if (node.value !== value) node.value = value ?? ""; } };
}
function booleanEditor(spec, input) {
  const box = h("input", { type: "checkbox", onchange: () => { word(); input(box.checked); } });
  const text = h("span");
  const word = () => (text.textContent = box.checked ? "Bật" : "Tắt");
  return { node: h("label", { class: "check" }, box, text), focus: box, show: (value) => { box.checked = value === true; word(); } };
}
function enumEditor(spec, input) {
  const node = h("select", { onchange: () => input(node.value) }, spec.options.map((option) => h("option", { value: option.value, title: option.description }, option.label)));
  return { node, show: (value) => (node.value = value) };
}
function setEditor(spec, input) {
  const boxes = spec.options.map((option) => h("input", { type: "checkbox", value: option.value, onchange: () => input(boxes.filter((box) => box.checked).map((box) => box.value)) }));
  return {
    node: h("span", { class: "checks" }, spec.options.map((option, index) => h("label", { class: "check", title: option.description }, boxes[index], option.label))),
    focus: boxes[0],
    show: (value) => boxes.forEach((box) => (box.checked = Array.isArray(value) && value.includes(box.value))),
  };
}
function mapEditor(spec, input) {
  let current = {};
  const node = button("", async () => {
    const next = await editMap(spec, current);
    if (next && !same(next, current)) { input(next); show(next); }
  });
  function show(value) {
    current = value || {};
    const count = Object.keys(current).length;
    node.textContent = count ? "Sửa " + count + " mục" : "Thêm mục";
    node.title = display(spec, current);
  }
  return { node, show };
}

function editMap(spec, value) {
  const object = spec.entry.type === "object";
  const fields = object ? spec.entry.fields : [spec.entry];
  const body = h("tbody");
  const rows = new Set();
  function add(name, item) {
    const row = { name: h("input", { type: "text", value: name, "aria-label": "Tên", spellcheck: "false" }), parts: fields.map((field) => (object ? item?.[field.key] : item) ?? field.default) };
    const editors = fields.map((field, index) => {
      const editor = createEditor(field, (next) => (row.parts[index] = next));
      editor.show(row.parts[index]);
      (editor.focus || editor.node).setAttribute("aria-label", field.label);
      return editor;
    });
    const node = h("tr", null, h("td", null, row.name), editors.map((editor) => h("td", null, editor.node)),
      h("td", { class: "control" }, button("Xóa", () => { rows.delete(row); node.remove(); })));
    rows.add(row);
    body.append(node);
    return row;
  }
  Object.entries(value).forEach(([name, item]) => add(name, item));
  if (!rows.size) add("", undefined);
  return openDialog({
    title: spec.label, wide: true, submitLabel: "Nhận thay đổi", cancelLabel: "Bỏ qua",
    body: [h("p", null, spec.description),
      h("div", { class: "table-wrap" }, h("table", { class: "grid form-grid" }, h("thead", null, h("tr", null, h("th", null, spec.keyLabel || "Tên"), fields.map((field) => h("th", null, field.label)), h("th"))), body)),
      button("Thêm dòng", () => add("", undefined).name.focus())],
    submit() {
      const next = {};
      for (const row of rows) {
        const name = row.name.value.trim();
        if (!name && row.parts.every((part, index) => same(part, fields[index].default))) continue;
        if (!name) throw Error("Có dòng chưa đặt tên.");
        if (Object.hasOwn(next, name)) throw Error("Tên " + name + " bị lặp.");
        next[name] = object ? Object.fromEntries(fields.map((field, index) => [field.key, row.parts[index]])) : row.parts[0];
      }
      const problem = checkValue(spec, next);
      if (problem) throw Error(problem);
      return next;
    },
  });
}

const makers = { integer: integerEditor, boolean: booleanEditor, enum: enumEditor, set: setEditor, map: mapEditor };
// Returns {node, focus?, show(value)}; input(value) is called for every edit made by the user.
export const createEditor = (spec, input) => (makers[spec.type] || textEditor)(spec, input);
