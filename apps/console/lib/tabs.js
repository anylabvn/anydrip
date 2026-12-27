import { h } from "./dom.js";

// A row of FOC402 mode tabs: square boxes, the chosen one light blue. A tab is a link when it
// changes the address, or a button when it only switches what the page shows.
export function createTabs(items, { label = "Chế độ xem" } = {}) {
  const nodes = new Map();
  const root = h("nav", { class: "tabs", "aria-label": label }, items.map((item) => {
    const node = item.href
      ? h("a", { class: "tab", href: item.href }, item.label)
      : h("button", { type: "button", class: "tab", onclick: () => item.onSelect?.(item.id) }, item.label);
    nodes.set(item.id, node);
    return node;
  }));
  return {
    root,
    set(active) {
      for (const [id, node] of nodes) {
        if (id === active) node.setAttribute("aria-current", node.tagName === "A" ? "page" : "true");
        else node.removeAttribute("aria-current");
      }
    },
  };
}
