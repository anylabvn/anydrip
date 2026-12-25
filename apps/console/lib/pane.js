import { h } from "./dom.js";

export function pane(title, { links = [], tools = [], className = "" } = {}, ...body) {
  return h("section", { class: ("pane " + className).trim(), "aria-label": title },
    h("header", null, h("h2", null, title), h("div", { class: "pane-tools" }, tools, links)),
    h("div", { class: "pane-body" }, body));
}
// A page whose only content is one table needs no second heading.
export const sheet = (label, body) => h("section", { class: "pane grow", "aria-label": label }, body);
export const link = (label, href, title) => h("a", { href, title }, label);
