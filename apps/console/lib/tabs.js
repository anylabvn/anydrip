import { h, observeResize } from "./dom.js";

// A row of FOC402 mode tabs: square boxes, the chosen one light blue. A tab is a link when it
// changes the address, or a button when it only switches what the page shows.
export function createTabs(items, { label = "Chế độ xem" } = {}) {
  const nodes = new Map();
  const indicator = h("span", { class: "tab-indicator", "aria-hidden": "true" });
  const root = h("nav", { class: "tabs", "aria-label": label }, indicator, items.map((item) => {
    const node = item.href
      ? h("a", { class: "tab", href: item.href }, item.label)
      : h("button", { type: "button", class: "tab", onclick: () => item.onSelect?.(item.id) }, item.label);
    nodes.set(item.id, node);
    return node;
  }));
  let activeId = null, placed = false;
  // Moves the pill under the chosen tab; the first placement is instant, later ones slide.
  function place() {
    const node = activeId == null ? null : nodes.get(activeId);
    if (!node?.isConnected || !root.clientWidth) { indicator.classList.remove("on"); return; }
    const box = root.getBoundingClientRect(), rect = node.getBoundingClientRect();
    if (!rect.width) { indicator.classList.remove("on"); return; }
    indicator.style.width = rect.width + "px";
    indicator.style.height = rect.height + "px";
    indicator.style.transform = "translate(" + (rect.left - box.left - root.clientLeft) + "px, " + (rect.top - box.top - root.clientTop) + "px)";
    indicator.classList.add("on");
    if (!placed) {
      placed = true;
      requestAnimationFrame(() => indicator.classList.add("ready"));
    }
  }
  const stopResize = observeResize(root, place);
  document.fonts?.ready.then(place);
  // Left/Right/Home/End move between tabs; button tabs switch immediately, link tabs wait for Enter.
  root.addEventListener("keydown", (event) => {
    const tabs = [...nodes.values()];
    const index = tabs.indexOf(document.activeElement);
    if (index < 0) return;
    let next = null;
    if (event.key === "ArrowRight") next = (index + 1) % tabs.length;
    else if (event.key === "ArrowLeft") next = (index - 1 + tabs.length) % tabs.length;
    else if (event.key === "Home") next = 0;
    else if (event.key === "End") next = tabs.length - 1;
    else return;
    event.preventDefault();
    const target = tabs[next];
    target.focus();
    if (target.tagName === "BUTTON") target.click();
  });
  return {
    root,
    set(active) {
      activeId = active;
      for (const [id, node] of nodes) {
        if (id === active) node.setAttribute("aria-current", node.tagName === "A" ? "page" : "true");
        else node.removeAttribute("aria-current");
      }
      place();
      requestAnimationFrame(place);
    },
    destroy: stopResize,
  };
}
