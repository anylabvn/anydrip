import { $, h, button, pruneResizeObservers, setText } from "./lib/dom.js";
import { icon } from "./lib/icons.js";
import { clock, span } from "./lib/format.js";
import { initTheme, setTheme, currentTheme, initDensity, currentDensity, setDensity } from "./lib/theme.js";
import { store, subscribe, startPolling, refresh } from "./lib/store.js";
import { startDirectory, readDirectory } from "./lib/directory.js";
import { draft, loadSettings } from "./config/draft.js";
import { reviewAndSave } from "./config/changes.js";
import { api } from "./lib/api.js";
import { closeWithMotion, finishClosingDialogs, focusables, prefersReducedMotion, toast, trapFocus } from "./lib/dialog.js";
import { createCommandPalette } from "./lib/command.js";
import { skeletonPage } from "./lib/skeleton.js";
import { parseHash, hashFor } from "./shell/routes.js";
import { createTree, sections, pageIcons } from "./shell/tree.js";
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
const SIDEBAR_KEY = "anydrip.sidebar";
const MAX_PANES = 4;
// List pages get a table-shaped skeleton; dashboards get cards.
const TABLE_PAGES = new Set(["requests", "events", "inventory", "sources", "trace"]);
// Pages a new pane starts with, in order, skipping the ones already open.
const PANE_DEFAULTS = ["charts", "input", "requests", "events", "output", "router", "supply", "optimize", "fleets", "inventory", "sources", "trace", "config", "presets", "system", "overview"];

initTheme();
initDensity();
const treeNode = $("#tree");
const updateTree = createTree(treeNode, { onCloseDrawer: (restoreFocus) => setDrawer(false, { restoreFocus }) });
const updateStatus = createStatusBar($("#status"));
const updateToolbar = initToolbar({ onLayout: setLayout, layout: () => panes.length, onCommand: () => palette.toggle(), onShortcuts: openShortcuts, onSidebar: toggleSidebar });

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

// Sidebar: collapsed on wide screens, a drawer on narrow ones. A hidden sidebar is inert so
// keyboard focus never lands on links that are off screen.
const narrow = matchMedia("(max-width: 900px)");
let drawerRelease = null;
function syncSidebarInert() {
  const drawer = narrow.matches && document.body.classList.contains("sidebar-open");
  const hidden = narrow.matches ? !drawer : document.body.classList.contains("sidebar-collapsed");
  treeNode.inert = hidden;
  for (const node of [$("#main"), $("#status")]) if (node) node.inert = drawer;
  if (hidden && treeNode.contains(document.activeElement)) {
    if (drawer) $("#sidebar-toggle")?.focus({ preventScroll: true });
    else $("#main")?.focus({ preventScroll: true });
  }
}
function setDrawer(open, { restoreFocus = false } = {}) {
  const wasOpen = document.body.classList.contains("sidebar-open");
  document.body.classList.toggle("sidebar-open", open);
  $("#sidebar-scrim").hidden = !open;
  $("#sidebar-toggle")?.setAttribute("aria-expanded", String(open));
  syncSidebarInert();
  if (open && !wasOpen) {
    drawerRelease?.();
    drawerRelease = trapFocus(treeNode, { onEscape: () => setDrawer(false, { restoreFocus: true }) });
    (treeNode.querySelector(".leaf[aria-current]") || treeNode.querySelector(".leaf") || treeNode.querySelector("button, a, select"))?.focus();
  } else if (!open && wasOpen) {
    drawerRelease?.();
    drawerRelease = null;
    if (restoreFocus) $("#sidebar-toggle")?.focus();
  }
}
function toggleSidebar() {
  if (narrow.matches) {
    setDrawer(!document.body.classList.contains("sidebar-open"));
    return;
  }
  const collapsed = document.body.classList.toggle("sidebar-collapsed");
  localStorage.setItem(SIDEBAR_KEY, collapsed ? "collapsed" : "open");
  $("#sidebar-toggle")?.setAttribute("aria-expanded", String(!collapsed));
  syncSidebarInert();
}
if (localStorage.getItem(SIDEBAR_KEY) === "collapsed" && !narrow.matches) document.body.classList.add("sidebar-collapsed");
$("#sidebar-toggle")?.setAttribute("aria-expanded", String(narrow.matches ? false : !document.body.classList.contains("sidebar-collapsed")));
$("#sidebar-scrim").addEventListener("click", () => setDrawer(false, { restoreFocus: true }));
syncSidebarInert();
narrow.addEventListener("change", () => {
  if (!narrow.matches) setDrawer(false);
  $("#sidebar-toggle")?.setAttribute("aria-expanded", String(narrow.matches ? document.body.classList.contains("sidebar-open") : !document.body.classList.contains("sidebar-collapsed")));
  syncSidebarInert();
});

let paneSerial = 0;
function pageMenu(pane) {
  const links = new Map();
  const list = h("div", { class: "menu pane-menu", role: "menu", hidden: true },
    sections.flatMap(([title, items]) => [
      h("div", { class: "menu-head", role: "presentation" }, title),
      ...items.map(([name, text]) => {
        const node = h("button", { type: "button", role: "menuitem" }, icon(pageIcons[name] || "dot", 16), text);
        node.addEventListener("click", () => { closeMenus(); setPanePage(pane, name); pane.select?.focus(); });
        links.set(name, node);
        return node;
      }),
    ]));
  return { list, links };
}

function buildPane(pane) {
  const serial = ++paneSerial;
  const title = h("h1", { id: "pane-title-" + serial });
  const pageIcon = h("span", { class: "pane-icon", "aria-hidden": "true" });
  const select = h("button", { type: "button", id: "pane-select-" + serial, class: "pane-select", "aria-haspopup": "menu", "aria-expanded": "false", "aria-controls": "pane-menu-" + serial, "aria-label": "Chọn trang", "aria-describedby": title.id }, pageIcon, title, h("span", { class: "caret", "aria-hidden": "true" }, icon("chevronDown", 14)));
  const menu = pageMenu(pane);
  menu.list.id = "pane-menu-" + serial;
  menu.list.setAttribute("aria-labelledby", select.id);
  menu.list.setAttribute("aria-label", "Chọn trang");
  const links = h("div", { class: "pane-links" });
  const actions = h("div", { class: "pane-bar-actions" });
  const maximize = h("button", { type: "button", class: "pane-win", title: "Mở rộng trang này", "aria-label": "Mở rộng" }, icon("maximize", 14));
  const close = h("button", { type: "button", class: "pane-win", title: "Đóng khung này", "aria-label": "Đóng" }, icon("x", 14));
  const bar = h("header", { class: "pane-bar" },
    h("div", { class: "pane-select-wrap" }, select, menu.list), links, actions, h("div", { class: "pane-wins" }, maximize, close));
  const content = h("div", { class: "pane-content" });
  const box = h("section", { class: "pane-box" }, bar, content);
  const items = () => [...menu.list.querySelectorAll('[role="menuitem"]')];
  const openMenu = (focus = "first") => {
    closeMenus(menu.list);
    menu.list.hidden = false;
    select.setAttribute("aria-expanded", "true");
    const list = items();
    (focus === "last" ? list.at(-1) : list[0])?.focus();
  };
  const closeMenu = (restore = false) => {
    menu.list.hidden = true;
    select.setAttribute("aria-expanded", "false");
    if (restore) select.focus();
  };
  select.addEventListener("click", (event) => {
    event.stopPropagation();
    if (menu.list.hidden) openMenu("first"); else closeMenu();
  });
  select.addEventListener("keydown", (event) => {
    if (event.key === "ArrowDown") { event.preventDefault(); openMenu("first"); }
    else if (event.key === "ArrowUp") { event.preventDefault(); openMenu("last"); }
    else if (event.key === "Escape" && !menu.list.hidden) { event.preventDefault(); closeMenu(true); }
  });
  menu.list.addEventListener("click", (event) => event.stopPropagation());
  menu.list.addEventListener("keydown", (event) => {
    const list = items();
    const index = list.indexOf(document.activeElement);
    if (event.key === "ArrowDown") { event.preventDefault(); list[(index + 1 + list.length) % list.length]?.focus(); }
    else if (event.key === "ArrowUp") { event.preventDefault(); list[(index - 1 + list.length) % list.length]?.focus(); }
    else if (event.key === "Home") { event.preventDefault(); list[0]?.focus(); }
    else if (event.key === "End") { event.preventDefault(); list.at(-1)?.focus(); }
    else if (event.key === "Escape") { event.preventDefault(); event.stopPropagation(); closeMenu(true); }
    else if (event.key === "Tab") {
      event.preventDefault();
      closeMenu();
      const all = focusables(document).filter((node) => !menu.list.contains(node));
      const at = all.indexOf(select);
      (event.shiftKey ? all[at - 1] : all[at + 1])?.focus();
      if (!document.activeElement || document.activeElement === document.body) select.focus();
    }
  });
  maximize.addEventListener("click", () => { maximizePane(pane); });
  close.addEventListener("click", () => { closePane(pane); });
  box.addEventListener("click", () => { if (activeIndex !== built.indexOf(pane)) setActive(built.indexOf(pane)); });
  Object.assign(pane, { title, icon: pageIcon, select, menu, links, actions, maximize, close, bar, content, box, view: null, name: "" });
}

function pageError(error) {
  return h("div", { class: "page-error", role: "alert" },
    h("span", { class: "page-error-icon" }, icon("alert", 26)),
    h("b", null, "Trang này gặp lỗi khi hiển thị."),
    h("span", { class: "page-error-text" }, "Lỗi nằm ở console hoặc dữ liệu trả về. Tải lại trang để thử lại; nếu vẫn lỗi, mở Tổng quan hoặc xem Sự kiện."),
    h("code", null, error?.message || String(error)),
    h("div", { class: "page-error-actions" },
      h("button", { type: "button", class: "primary", onclick: () => location.reload() }, "Tải lại trang"),
      h("a", { class: "button", href: "#overview" }, "Về Tổng quan"),
      h("a", { class: "button", href: "#events?level=error" }, "Xem sự kiện lỗi")));
}

function retryConnection() {
  refresh();
  readDirectory();
  loadSettings(true).catch(() => {});
}

// Shown in place of the page when the console has never reached AnyDrip, so a first open while it is down explains itself.
function offlineCard() {
  return h("div", { class: "page-offline", role: "alert", hidden: true },
    h("span", { class: "empty-icon" }, icon("wifiOff", 22)),
    h("b", null, "Chưa kết nối được với AnyDrip"),
    h("span", { class: "empty-text" }, "AnyDrip có thể chưa chạy hoặc cổng quản trị đã đổi. Kiểm tra ứng dụng đang chạy rồi thử lại."),
    h("span", { class: "empty-action" }, button("Thử lại ngay", retryConnection, { class: "primary" })));
}

function mountPane(pane, route) {
  pane.view?.destroy?.();
  const name = pane.page;
  pane.name = name;
  try {
    pane.view = pages[name].mount({
      route,
      setTitle: (title) => { setText(pane.title, title); if (pane === panes[activeIndex]) document.title = title + " - AnyDrip"; },
    });
  } catch (error) {
    console.error(error);
    pane.view = { title: "Lỗi", root: pageError(error) };
  }
  setText(pane.title, pane.view.title);
  pane.box.setAttribute("aria-label", pane.view.title);
  pane.maximize.setAttribute("aria-label", "Mở rộng " + pane.view.title);
  pane.close.setAttribute("aria-label", "Đóng " + pane.view.title);
  pane.icon.replaceChildren(icon(pageIcons[name] || "dot", 16));
  pane.links.replaceChildren(...(pane.view.links || []));
  pane.actions.replaceChildren(...(pane.view.actions || []));
  const offline = offlineCard();
  const page = h("div", { class: "page page-" + name }, pane.view.root, offline);
  pane.content.replaceChildren(page);
  pruneResizeObservers();
  Object.assign(pane, { pageNode: page, offline });
  if (!store.snapshot && store.connected !== false) {
    page.append(skeletonPage(TABLE_PAGES.has(name) ? "table" : "cards"));
    page.setAttribute("aria-busy", "true");
  }
  paintOffline();
  pane.box.dataset.page = name;
  for (const [pageName, node] of pane.menu.links) {
    if (pageName === name) node.setAttribute("aria-current", "page");
    else node.removeAttribute("aria-current");
  }
  try { pane.view.update?.(store); } catch (error) { console.error(error); }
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
  pruneResizeObservers();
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

const bannerNode = $("#banner");
const bannerText = h("span", { class: "banner-text" });
bannerNode.replaceChildren(icon("wifiOff", 16), bannerText, button("Thử lại ngay", retryConnection, { class: "banner-retry" }));

function paintOffline() {
  const offline = store.connected === false && !store.snapshot;
  for (const pane of panes) {
    if (!pane.offline) continue;
    pane.offline.hidden = !offline;
    pane.pageNode?.classList.toggle("offline", offline);
    if (pane.view?.root) pane.view.root.hidden = offline;
  }
}

function showShell() {
  updateTree({ fleets: store.snapshot?.fleets, schema: draft.schema, draft });
  updateStatus(store, draft.changes().length);
  updateToolbar(store);
  const lost = store.connected === false;
  bannerNode.hidden = !lost;
  viewRoot.classList.toggle("stale", lost);
  if (lost) {
    const tries = store.attempts > 1 ? " Đã thử lại " + store.attempts + " lần." : "";
    setText(bannerText, store.snapshot
      ? `Mất kết nối với AnyDrip từ ${clock(store.lostAt)} (${span(Date.now() - store.lostAt)}). Đang hiện số liệu đọc lúc ${clock(store.readAt)}.${tries} Tự thử lại mỗi giây.`
      : `Chưa kết nối được với AnyDrip. Hãy kiểm tra ứng dụng còn chạy không.${tries} Tự thử lại mỗi giây.`);
  }
  paintOffline();
}

function navigate() {
  const route = parseHash();
  const name = Object.hasOwn(pages, route.page) ? route.page : "overview";
  if (document.body.classList.contains("sidebar-open")) setDrawer(false);
  const pane = panes[activeIndex];
  if (!pane) return;
  if (pane.name !== name) {
    pane.page = name;
    mountPane(pane, route);
    savePanes();
    if (pane === panes[activeIndex]) document.title = pane.view.title + " - AnyDrip";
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

// Command palette actions.
const palette = createCommandPalette({
  actions: [
    { id: "action:save", title: "Xem và ghi thay đổi cấu hình", hint: "Ctrl S", icon: "save", keywords: "luu ghi cau hinh", run: () => { if (draft.changes().length) reviewAndSave(); else toast("Không có thay đổi chưa ghi."); } },
    { id: "action:refresh", title: "Đọc lại số liệu", icon: "refresh", keywords: "tai lai lam moi", run: () => { refresh(); readDirectory(); loadSettings(true).catch(() => {}); toast("Đã đọc lại số liệu."); } },
    { id: "action:new-fleet", title: "Tạo nhóm provider mới", icon: "plus", keywords: "them nhom fleet", run: () => { location.hash = "#fleets/new"; } },
    { id: "action:add-proxy", title: "Mở danh sách proxy", icon: "inventory", keywords: "them nhap proxy danh sach", run: () => { location.hash = "#inventory"; } },
    { id: "action:errors", title: "Xem sự kiện lỗi", icon: "alert", keywords: "su kien loi events error", run: () => { location.hash = "#events?level=error"; } },
    { id: "action:pause", title: "Tạm dừng hoặc nhận lại yêu cầu", icon: "pause", keywords: "dung nhan queue", run: async () => {
      const paused = !!store.snapshot?.input?.paused;
      try { await api("queue", { action: paused ? "resume" : "pause" }); toast(paused ? "Đã nhận lại yêu cầu." : "Đã tạm dừng nhận."); refresh(); }
      catch (error) { toast(error.message, "error"); }
    } },
    { id: "action:quick-stop", title: "Dừng nhanh hoặc chạy tiếp", icon: "zap", keywords: "dung nhanh stop khan cap", run: () => updateToolbar.quickStop?.() },
    { id: "action:sidebar", title: "Ẩn hoặc hiện thanh bên", hint: "[", icon: "panel", keywords: "an hien thanh ben sidebar", run: () => toggleSidebar() },
    { id: "action:theme", title: "Đổi giao diện sáng / tối", icon: "sun", keywords: "theme dark light giao dien", run: () => {
      setTheme(currentTheme() === "dark" ? "light" : "dark");
      toast("Đã đổi giao diện.");
    } },
    { id: "action:density", title: "Đổi mật độ bảng (thoáng / gọn)", icon: "density", keywords: "mat do bang density gon thoang dong", run: () => {
      setDensity(currentDensity() === "compact" ? "comfortable" : "compact");
      toast(currentDensity() === "compact" ? "Bảng ở mật độ gọn." : "Bảng ở mật độ thoáng.");
    } },
    { id: "action:shortcuts", title: "Xem phím tắt", hint: "?", icon: "keyboard", keywords: "phim tat shortcuts", run: () => openShortcuts() },
  ],
});

const SHORTCUTS = [
  ["Mở tìm kiếm và lệnh", ["Ctrl", "K"]],
  ["Xem và ghi thay đổi cấu hình", ["Ctrl", "S"]],
  ["Tìm thông số ở trang cấu hình", ["/"]],
  ["So sánh JSON đang dán", ["Ctrl", "Enter"]],
  ["Ẩn hoặc hiện thanh bên", ["["]],
  ["Xem phím tắt", ["?"]],
  ["Đóng menu, hộp thoại", ["Esc"]],
  ["Xóa nhanh ô tìm thông số", ["Esc"]],
  ["Chuyển dòng, đầu/cuối trong bảng", ["↑", "↓", "Home", "End"]],
  ["Mở yêu cầu đang chọn", ["Enter"]],
  ["Xem từng thời điểm trên biểu đồ", ["←", "→", "Home", "End"]],
];
function openShortcuts() {
  finishClosingDialogs();
  if ($("#shortcuts-dialog") || document.querySelector("dialog[open]")) return;
  closeMenus();
  const previous = document.activeElement instanceof HTMLElement ? document.activeElement : null;
  let release = null, finished = false;
  const finalize = () => {
    if (finished) return;
    finished = true;
    release?.();
    release = null;
    if (document.activeElement === document.body || !document.activeElement) {
      (previous?.isConnected ? previous : $("#main"))?.focus({ preventScroll: true });
    }
  };
  const finish = () => { if (dialog.open) dialog.close(); finalize(); };
  const requestClose = () => closeWithMotion(dialog, finish);
  const form = h("form", { method: "dialog" },
    h("div", { class: "dialog-head" }, h("h2", { id: "shortcuts-title" }, "Phím tắt"), h("button", { type: "button", class: "dialog-close", id: "shortcuts-close", "aria-label": "Đóng hộp thoại", title: "Đóng", onclick: requestClose }, icon("x", 16))),
    h("div", { class: "dialog-body", id: "shortcuts-body" },
      h("div", { class: "shortcut-grid" }, SHORTCUTS.map(([text, keys]) =>
        h("div", { class: "shortcut-row" }, h("span", null, text), h("span", null, keys.map((key) => h("kbd", null, key))))))),
    h("div", { class: "dialog-actions" }, h("button", { type: "submit" }, "Đóng")));
  const dialog = h("dialog", { id: "shortcuts-dialog", "aria-labelledby": "shortcuts-title" }, form);
  form.addEventListener("submit", (event) => { event.preventDefault(); requestClose(); });
  dialog.addEventListener("cancel", (event) => { event.preventDefault(); requestClose(); });
  dialog.addEventListener("click", (event) => { if (event.target === dialog) requestClose(); });
  dialog.addEventListener("close", () => { if (!dialog.classList.contains("closing")) { finalize(); dialog.remove(); } });
  document.body.append(dialog);
  dialog.showModal();
  release = trapFocus(dialog, { onEscape: requestClose });
  dialog.querySelector(".dialog-close")?.focus();
}

document.addEventListener("keydown", (event) => {
  if (event.defaultPrevented || document.querySelector("dialog[open]")) return;
  const typing = /^(INPUT|TEXTAREA|SELECT)$/.test(event.target?.tagName) || event.target?.isContentEditable;
  const mod = event.ctrlKey || event.metaKey;
  if (mod && event.key.toLowerCase() === "k") { event.preventDefault(); closeMenus(); palette.toggle(); return; }
  if (mod && event.key.toLowerCase() === "s") {
    event.preventDefault();
    if (draft.changes().length) reviewAndSave(); else toast("Không có thay đổi chưa ghi.");
    return;
  }
  if (typing || mod || event.altKey) return;
  if (event.key === "?") { event.preventDefault(); openShortcuts(); }
  else if (event.key === "[") { event.preventDefault(); toggleSidebar(); }
});

let lastRecovered = 0;
subscribe(() => {
  if (store.recoveredAt && store.recoveredAt !== lastRecovered) {
    lastRecovered = store.recoveredAt;
    toast("Đã kết nối lại với AnyDrip.");
  }
  if (store.connected) loadSettings().catch(() => {});
  for (const pane of panes) {
    try { pane.view?.update?.(store); } catch (error) { console.error(error); }
    if (store.snapshot || store.connected === false) {
      const skeleton = pane.content.querySelector(".skeleton-page");
      if (skeleton && !skeleton.classList.contains("leaving")) {
        pane.pageNode?.removeAttribute("aria-busy");
        if (prefersReducedMotion()) skeleton.remove();
        else {
          skeleton.classList.add("leaving");
          setTimeout(() => skeleton.remove(), 150);
        }
      }
    }
  }
  showShell();
});
draft.subscribe(showShell);
window.addEventListener("hashchange", navigate);
window.addEventListener("beforeunload", (event) => { if (draft.changes().length) event.preventDefault(); });
document.addEventListener("click", () => { for (const pane of built) { pane.menu.list.hidden = true; pane.select.setAttribute("aria-expanded", "false"); } });
document.addEventListener("keydown", (event) => {
  if (event.key !== "Escape") return;
  if (document.body.classList.contains("sidebar-open")) setDrawer(false);
  for (const pane of built) { pane.menu.list.hidden = true; pane.select.setAttribute("aria-expanded", "false"); }
});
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
