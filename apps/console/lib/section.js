import { h } from "./dom.js";
import { icon } from "./icons.js";

// A collapsible section with the light-blue bar of the FOC402 realtime view ("▾ Currents").
export function createSection(title, { open = true, links = [], className = "" } = {}, ...body) {
  const caret = h("span", { class: "caret", "aria-hidden": "true" }, icon("chevronDown", 14));
  const toggle = h("button", { type: "button", class: "section-toggle", "aria-expanded": String(open) }, caret, h("span", null, title));
  const content = h("div", { class: "section-body" }, ...body);
  const root = h("section", { class: ("section " + className).trim(), "aria-label": title },
    h("div", { class: "section-head" }, toggle, links.length ? h("div", { class: "section-tools" }, links) : null),
    content);
  const show = (value) => {
    content.hidden = !value;
    toggle.setAttribute("aria-expanded", String(value));
    root.classList.toggle("collapsed", !value);
  };
  toggle.addEventListener("click", () => show(content.hidden));
  show(open);
  return { root, content, show };
}

// Label/value rows like the Currents / Voltage & duty blocks: label left, value right.
export function createRows(rows, label) {
  const built = rows.map(([name, get]) => {
    const value = h("div", { class: "row-value" });
    const node = h("div", { class: "row" }, h("div", { class: "row-label" }, name), value);
    return { node, value, get };
  });
  const root = h("div", { class: "rows", role: "list", "aria-label": label }, built.map((row) => row.node));
  return {
    root,
    update(source) {
      for (const row of built) {
        const next = row.get(source);
        if (next == null) { row.node.hidden = true; continue; }
        row.node.hidden = false;
        if (typeof next === "string" || typeof next === "number") row.value.textContent = String(next);
        else row.value.replaceChildren(...(Array.isArray(next) ? next : [next]));
      }
    },
  };
}
