import { $, h, setText } from "./lib/dom.js";
import { clock, span } from "./lib/format.js";
import { initTheme } from "./lib/theme.js";
import { store, subscribe, startPolling } from "./lib/store.js";
import { startDirectory } from "./lib/directory.js";
import { draft, loadSettings } from "./config/draft.js";
import { parseHash, hashFor } from "./shell/routes.js";
import { createTree, sections } from "./shell/tree.js";
import { createStatusBar } from "./shell/statusbar.js";
import { initToolbar, closeMenus } from "./shell/toolbar.js";
import * as overview from "./pages/overview.js";
import * as input from "./pages/input.js";
import * as router from "./pages/router.js";
import * as output from "./pages/output.js";
import * as requests from "./pages/requests.js";
import * as charts from "./pages/charts.js";
import * as fleets from "./pages/fleets.js";
import * as optimize from "./pages/optimize.js";
import * as supply from "./pages/supply.js";
import * as inventory from "./pages/inventory.js";
import * as sources from "./pages/sources.js";
import * as trace from "./pages/trace.js";
import * as events from "./pages/events.js";
import * as config from "./pages/config.js";
import * as presets from "./pages/presets.js";
import * as system from "./pages/system.js";

// A page exports mount(context) -> {title, root, links?, actions?, update?(store), route?(route), destroy?()}.
// route() returning true means the open page handled the new address itself.
const pages = { overview, input, router, output, requests, charts, fleets, optimize, supply, inventory, sources, trace, events, config, presets, system };
const PANES_KEY = "anydrip.panes";
const MAX_PANES = 4;
// Pages a new pane starts with, in order, skipping the ones already open.
const PANE_DEFAULTS = ["charts", "input", "requests", "events", "output", "router", "supply", "optimize", "fleets", "inventory", "sources", "trace", "config", "presets", "system", "overview"];

initTheme();
const updateTree = createTree($("#tree"));
const updateStatus = createStatusBar($("#status"));
const updateToolbar = initToolbar({ onLayout: setLayout, layout: () => panes.length });

function loadPanes() {
  try {
    const saved = JSON.parse(localStorage.getItem(PANES_KEY) || "[]");
    const list = Array.isArray(saved) ? saved.filter((name) => Object.hasOwn(pages, name)).slice(0, MAX_PANES) : [];
    return list.length ? list.map((page) => ({ page })) : [{ page: "overview" }];
  } catch {
    return [{ page: "overview" }];
  }
}
const savePanes = () => localStorage.setItem(PANES_KEY, JSON.stringify(panes.map((pane) => pane.page)));

let panes = loadPanes();
let activeIndex = 0;
const built = [];
const viewRoot = $("#view");

function pageMenu(pane) {
  const links = new Map();
  const list = h("div", { class: "menu pane-menu", role: "menu", hidden: true },
    sections.flatMap(([title, items]) => [
      h("div", { class: "menu-head" }, title),
      ...items.map(([name, text]) => {
        const node = h("button", { type: "button", role: "menuitem" }, text);
        node.addEventListener("click", () => { closeMenus(); setPanePage(pane, name); });
        links.set(name, node);
        return node;
      }),
    ]));
  return { list, links };
}

function buildPane(pane) {
  const title = h("h1");
  const select = h("button", { type: "button", class: "pane-select", "aria-haspopup": "menu", "aria-expanded": "false", "aria-label": "Chọn trang" }, title, h("span", { class: "caret", "aria-hidden": "true" }, "▾"));
  const menu = pageMenu(pane);
  const links = h("div", { class: "pane-links" });
  const actions = h("div", { class: "pane-bar-actions" });
  const maximize = h("button", { type: "button", class: "pane-win", title: "Mở rộng trang này", "aria-label": "Mở rộng" }, "▢");
  const close = h("button", { type: "button", class: "pane-win", title: "Đóng khung này", "aria-label": "Đóng" }, "✕");
  const bar = h("header", { class: "pane-bar" },
    h("div", { class: "pane-select-wrap" }, select, menu.list), links, actions, h("div", { class: "pane-wins" }, maximize, close));
  const content = h("div", { class: "pane-content" });
  const box = h("section", { class: "pane-box" }, bar, content);
  select.addEventListener("click", (event) => {
    event.stopPropagation();
    const open = menu.list.hidden;
    closeMenus(menu.list);
    menu.list.hidden = !open;
    select.setAttribute("aria-expanded", String(open));
  });
  menu.list.addEventListener("click", (event) => event.stopPropagation());
  maximize.addEventListener("click", () => { maximizePane(pane); });
  close.addEventListener("click", () => { closePane(pane); });
  box.addEventListener("click", () => { if (activeIndex !== built.indexOf(pane)) setActive(built.indexOf(pane)); });
  Object.assign(pane, { title, select, menu, links, actions, maximize, close, bar, content, box, view: null, name: "" });
}

function mountPane(pane, route) {
  pane.view?.destroy?.();
  const name = pane.page;
  pane.name = name;
  pane.view = pages[name].mount({
    route,
    setTitle: (title) => { setText(pane.title, title); if (pane === panes[activeIndex]) document.title = title + " - AnyDrip"; },
  });
  setText(pane.title, pane.view.title);
  pane.links.replaceChildren(...(pane.view.links || []));
  pane.actions.replaceChildren(...(pane.view.actions || []));
  pane.content.replaceChildren(h("div", { class: "page page-" + name }, pane.view.root));
  pane.box.dataset.page = name;
  for (const [page, node] of pane.menu.links) {
    if (page === name) node.setAttribute("aria-current", "page");
    else node.removeAttribute("aria-current");
  }
  pane.view.update?.(store);
}

function setActive(index) {
  if (index === activeIndex || !panes[index]) return;
  activeIndex = index;
  paintActive();
  const pane = panes[index];
  if (parseHash().page !== pane.page) location.hash = hashFor(pane.page);
  else document.title = pane.title.textContent + " - AnyDrip";
}

function paintActive() {
  built.forEach((pane, index) => {
    pane.box.classList.toggle("active", index === activeIndex);
    if (index === activeIndex) {
      pane.bar.id = "head";
      pane.links.id = "head-links";
      pane.actions.id = "head-actions";
    } else {
      pane.bar.removeAttribute("id");
      pane.links.removeAttribute("id");
      pane.actions.removeAttribute("id");
    }
    pane.maximize.hidden = panes.length < 2;
    pane.close.hidden = panes.length < 2;
  });
}

function renderPanes() {
  for (const pane of panes) if (!pane.box) buildPane(pane);
  for (const pane of built) if (!panes.includes(pane)) pane.view?.destroy?.();
  built.length = 0;
  built.push(...panes);
  const grid = h("div", { class: "panes" + (panes.length > 1 ? " multi" : "") }, built.map((pane) => pane.box));
  grid.style.gridTemplateColumns = "repeat(" + panes.length + ", minmax(0, 1fr))";
  viewRoot.replaceChildren(grid);
  if (activeIndex >= panes.length) activeIndex = panes.length - 1;
  paintActive();
}

function setPanePage(pane, name) {
  if (!Object.hasOwn(pages, name)) return;
  const index = panes.indexOf(pane);
  if (index === activeIndex) {
    if (parseHash().page !== name) location.hash = hashFor(name);
    return;
  }
  pane.page = name;
  mountPane(pane, { page: name, args: [], query: new URLSearchParams() });
  savePanes();
}

function setLayout(count) {
  count = Math.max(1, Math.min(MAX_PANES, count));
  if (count === panes.length) return;
  while (panes.length < count) {
    const used = new Set(panes.map((pane) => pane.page));
    panes.push({ page: PANE_DEFAULTS.find((name) => !used.has(name)) || "overview" });
  }
  while (panes.length > count) panes.pop();
  if (activeIndex >= panes.length) activeIndex = panes.length - 1;
  savePanes();
  renderPanes();
  for (const pane of panes) if (!pane.view) mountPane(pane, parseHash().page === pane.page ? parseHash() : { page: pane.page, args: [], query: new URLSearchParams() });
  paintActive();
  showShell();
}

function maximizePane(pane) {
  const index = panes.indexOf(pane);
  if (index < 0) return;
  panes = [{ page: pane.page }];
  activeIndex = 0;
  savePanes();
  renderPanes();
  if (!panes[0].view) mountPane(panes[0], parseHash());
  paintActive();
  if (parseHash().page !== panes[0].page) location.hash = hashFor(panes[0].page);
  showShell();
}

function closePane(pane) {
  if (panes.length < 2) return;
  const index = panes.indexOf(pane);
  if (index < 0) return;
  panes.splice(index, 1);
  if (activeIndex >= panes.length) activeIndex = panes.length - 1;
  savePanes();
  renderPanes();
  showShell();
}

function showShell() {
  updateTree({ fleets: store.snapshot?.fleets, schema: draft.schema, draft });
  updateStatus(store, draft.changes().length);
  updateToolbar(store);
  const banner = $("#banner");
  const lost = store.connected === false;
  banner.hidden = !lost;
  viewRoot.classList.toggle("stale", lost);
  if (lost) setText(banner, store.snapshot
    ? `Mất kết nối với AnyDrip từ ${clock(store.lostAt)} (${span(Date.now() - store.lostAt)}). Đang hiện số liệu đọc lúc ${clock(store.readAt)}. Tự thử lại mỗi giây.`
    : "Chưa kết nối được với AnyDrip. Hãy kiểm tra ứng dụng còn chạy không. Tự thử lại mỗi giây.");
}

function navigate() {
  const route = parseHash();
  const name = Object.hasOwn(pages, route.page) ? route.page : "overview";
  const pane = panes[activeIndex];
  if (!pane) return;
  if (pane.name !== name) {
    pane.page = name;
    mountPane(pane, route);
    savePanes();
  } else if (pane.view?.route?.(route)) {
    setText(pane.title, pane.view.title);
    if (pane === panes[activeIndex]) document.title = pane.view.title + " - AnyDrip";
  } else {
    pane.page = name;
    mountPane(pane, route);
    savePanes();
  }
  showShell();
}

subscribe(() => {
  if (store.connected) loadSettings().catch(() => {});
  for (const pane of panes) pane.view?.update?.(store);
  showShell();
});
draft.subscribe(showShell);
window.addEventListener("hashchange", navigate);
window.addEventListener("beforeunload", (event) => { if (draft.changes().length) event.preventDefault(); });
document.addEventListener("click", () => { for (const pane of built) { pane.menu.list.hidden = true; pane.select.setAttribute("aria-expanded", "false"); } });
document.addEventListener("keydown", (event) => { if (event.key === "Escape") for (const pane of built) { pane.menu.list.hidden = true; pane.select.setAttribute("aria-expanded", "false"); } });
$("#skip").addEventListener("click", (event) => { event.preventDefault(); $("#main").focus(); });

// First load: the address names the page of the first pane.
const first = parseHash();
if (Object.hasOwn(pages, first.page)) panes[0].page = first.page;
renderPanes();
for (const pane of panes) mountPane(pane, pane === panes[activeIndex] ? first : { page: pane.page, args: [], query: new URLSearchParams() });
paintActive();
showShell();
startPolling();
startDirectory();
