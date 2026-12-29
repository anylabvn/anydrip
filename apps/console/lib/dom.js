const SVG = "http://www.w3.org/2000/svg";

function assign(node, props) {
  for (const [name, value] of Object.entries(props || {})) {
    if (value == null || value === false) continue;
    if (name.startsWith("on")) node.addEventListener(name.slice(2).toLowerCase(), value);
    else if (name === "value") node.value = value;
    else if (name === "checked") node.checked = true;
    else node.setAttribute(name, value === true ? "" : value);
  }
}

// Children are always inserted as nodes or text, so remote strings are never parsed as HTML.
function append(node, children) {
  for (const child of children.flat(Infinity))
    if (child != null && child !== false) node.append(child);
  return node;
}

export function h(tag, props, ...children) {
  const node = document.createElement(tag);
  append(node, children);
  assign(node, props);
  return node;
}

export function svg(tag, props, ...children) {
  const node = document.createElementNS(SVG, tag);
  assign(node, props);
  return append(node, children);
}

export const $ = (selector, root = document) => root.querySelector(selector);

export function setText(node, text) {
  if (node.textContent !== text) node.textContent = text;
}

// Puts existing nodes in the given order while touching only those that are out of place,
// which keeps scroll position, selection and focus.
export function reorder(parent, nodes) {
  const focused = parent.contains(document.activeElement) ? document.activeElement : null;
  const wanted = new Set(nodes);
  for (const child of [...parent.children]) if (!wanted.has(child)) child.remove();
  let cursor = parent.firstElementChild;
  for (const node of nodes) {
    if (node === cursor) cursor = cursor.nextElementSibling;
    else parent.insertBefore(node, cursor);
  }
  if (focused?.isConnected && document.activeElement !== focused) focused.focus({ preventScroll: true });
}

export function button(label, onClick, props = {}) {
  return h("button", { type: "button", ...props, onclick: onClick }, label);
}

// One ResizeObserver for every table and tab bar, so navigating between pages never piles up
// observers on detached nodes. pruneResizeObservers() drops the ones whose node left the page.
const resizeHandlers = new Map();
const resizeObserver = typeof ResizeObserver === "function" ? new ResizeObserver((entries) => {
  for (const entry of entries) {
    const handler = resizeHandlers.get(entry.target);
    if (!handler) continue;
    if (!entry.target.isConnected) { resizeHandlers.delete(entry.target); resizeObserver.unobserve(entry.target); continue; }
    handler();
  }
}) : null;
export function observeResize(node, handler) {
  if (!resizeObserver) return () => {};
  resizeHandlers.set(node, handler);
  resizeObserver.observe(node);
  return () => { resizeHandlers.delete(node); resizeObserver.unobserve(node); };
}
export function pruneResizeObservers() {
  if (!resizeObserver) return;
  for (const node of [...resizeHandlers.keys()]) {
    if (node.isConnected) continue;
    resizeHandlers.delete(node);
    resizeObserver.unobserve(node);
  }
}
