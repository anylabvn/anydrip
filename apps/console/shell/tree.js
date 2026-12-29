import { h, reorder, setText } from "../lib/dom.js";
import { icon } from "../lib/icons.js";
import { badge, label } from "../lib/labels.js";
import { hashFor, parseHash } from "./routes.js";

export const sections = [
  ["Giám sát", [["overview", "Tổng quan"], ["input", "Relay đầu vào"], ["router", "9Router"], ["output", "Relay đầu ra"], ["requests", "Yêu cầu"], ["charts", "Biểu đồ"]]],
  ["Mục tiêu", [["fleets", "Nhóm provider"], ["optimize", "Phương án tối ưu"]]],
  ["Proxy", [["supply", "Cung cấp proxy"], ["inventory", "Danh sách proxy"], ["sources", "Nguồn proxy"]]],
  ["Chẩn đoán", [["trace", "Theo vết yêu cầu"], ["events", "Sự kiện"]]],
  ["Cấu hình & hệ thống", [["config", "Tất cả thông số"], ["presets", "Bộ giá trị và JSON"], ["system", "Ứng dụng và 9Router"]]],
];

export const pageIcons = {
  overview: "overview", input: "input", router: "router", output: "output", requests: "requests", charts: "charts",
  fleets: "fleets", optimize: "optimize", supply: "supply", inventory: "inventory", sources: "sources",
  trace: "trace", events: "events", config: "config", presets: "presets", system: "system",
};

// One-line descriptions and extra search words for the command palette.
export const pageHints = {
  overview: "Sức khỏe và số liệu trực tiếp", input: "Chặng nhận yêu cầu", router: "Chặng chuyển tiếp",
  output: "Gửi HTTP và mở proxy", requests: "Sổ yêu cầu gần đây", charts: "Biểu đồ theo thời gian",
  fleets: "Pool provider", optimize: "Đề xuất cỡ pool", supply: "Cân đối proxy",
  inventory: "Danh sách proxy", sources: "Nguồn tải proxy", trace: "Từng bước của yêu cầu",
  events: "Nhật ký relay", config: "Toàn bộ thông số", presets: "Bộ giá trị và JSON",
  system: "Tiến trình, phiên bản, đăng nhập",
};
export const pageKeywords = {
  overview: "tong quan home dashboard trang chu", input: "relay dau vao ingress nhan",
  router: "9router router chuyen tiep", output: "relay dau ra egress gui",
  requests: "yeu cau requests so", charts: "bieu do charts do thi",
  fleets: "nhom provider fleet pool", optimize: "toi uu optimize de xuat",
  supply: "cung cap proxy supply can doi", inventory: "danh sach proxy inventory",
  sources: "nguon proxy sources tai", trace: "theo vet trace waterfall",
  events: "su kien events nhat ky logs", config: "tat ca thong so cau hinh settings",
  presets: "bo gia tri json presets backup", system: "ung dung 9router he thong runtime tien trinh",
};

const COLLAPSED_KEY = "anydrip.tree.collapsed";
function readCollapsed() {
  try { return new Set(JSON.parse(localStorage.getItem(COLLAPSED_KEY) || "[]")); } catch { return new Set(); }
}
const collapsed = readCollapsed();
const saveCollapsed = () => localStorage.setItem(COLLAPSED_KEY, JSON.stringify([...collapsed]));

// Builds one keyed list of links; called again it only patches what changed.
function childList(parent) {
  const known = new Map();
  return (items) => {
    const nodes = items.map((item) => {
      let node = known.get(item.href);
      if (!node) {
        node = h("a", { href: item.href, class: "leaf" },
          h("span", { class: "leaf-icon" }), h("span", { class: "leaf-text" }), h("small"), h("span", { class: "sr-only" }));
        known.set(item.href, node);
      }
      const iconName = item.icon || pageIcons[item.page] || "dot";
      if (node.dataset.icon !== iconName) {
        node.dataset.icon = iconName;
        node.firstChild.replaceChildren(icon(iconName, 16));
      }
      setText(node.children[1], item.text);
      setText(node.children[2], item.note || "");
      setText(node.children[3], item.status || "");
      const className = "leaf " + (item.className || "") + (item.tone ? " tone-" + item.tone : "");
      if (node.className !== className) node.className = className;
      if (item.current) node.setAttribute("aria-current", "page");
      else node.removeAttribute("aria-current");
      node.title = item.title || item.text;
      return node;
    });
    reorder(parent, nodes);
  };
}

export function createTree(root, { onCloseDrawer } = {}) {
  function closeDrawer(restoreFocus = true) {
    if (onCloseDrawer) { onCloseDrawer(restoreFocus); return; }
    document.body.classList.remove("sidebar-open");
    const scrim = document.getElementById("sidebar-scrim");
    if (scrim) scrim.hidden = true;
    document.getElementById("sidebar-toggle")?.setAttribute("aria-expanded", "false");
  }
  const lists = new Map();
  const groups = sections.map(([title, pages], index) => {
    const list = h("div", { class: "leaves", id: "nav-list-" + index });
    lists.set(title, { pages, update: childList(list) });
    const open = !collapsed.has(title);
    const head = h("button", { type: "button", class: "nav-head", "aria-expanded": String(open), "aria-controls": list.id },
      h("span", { class: "chev", "aria-hidden": "true" }, icon("chevronDown", 12)), h("span", { class: "num" }, String(index + 1)), h("span", { class: "name" }, title));
    list.hidden = !open;
    head.addEventListener("click", () => {
      const next = head.getAttribute("aria-expanded") !== "true";
      head.setAttribute("aria-expanded", String(next));
      list.hidden = !next;
      if (next) collapsed.delete(title); else collapsed.add(title);
      saveCollapsed();
    });
    return h("section", { class: "nav-group", "aria-label": title }, head, list);
  });
  const clock = h("span", { id: "tree-clock" });
  const foot = h("div", { class: "tree-foot" },
    h("div", { class: "conn" },
      h("select", { id: "conn-select", "aria-label": "Nguồn dữ liệu", title: "Chọn nguồn dữ liệu để xem" }),
      h("button", { type: "button", class: "icon-button", id: "refresh", title: "Đọc lại số liệu", "aria-label": "Đọc lại số liệu" }, icon("refresh", 16))),
    h("div", { class: "tree-meta" }, h("span", null, "AnyDrip · Relay Console"), clock));
  const close = h("button", { type: "button", class: "icon-button tree-close", "aria-label": "Đóng thanh bên", title: "Đóng" }, icon("x", 16));
  close.addEventListener("click", () => closeDrawer(true));
  const head = h("div", { class: "tree-head" }, h("span", null, "Điều hướng"), close);
  root.replaceChildren(head, h("div", { class: "tree-scroll" }, groups), foot);
  root.addEventListener("click", (event) => {
    if (event.target.closest("a.leaf") && matchMedia("(max-width: 900px)").matches) closeDrawer(false);
  });
  const tick = () => setText(clock, new Date().toLocaleTimeString("vi-VN", { hour: "2-digit", minute: "2-digit" }));
  tick();
  setInterval(() => { if (!document.hidden) tick(); }, 30000);
  document.addEventListener("visibilitychange", () => { if (!document.hidden) tick(); });

  return function update({ fleets }) {
    const route = parseHash();
    const fleetId = route.page === "fleets" && route.args[0] && !["config", "new"].includes(route.args[0]) ? route.args[0] : null;
    for (const [title, { pages, update: patch }] of lists) {
      const items = pages.map(([page, text]) => {
        const current = page === "fleets" ? route.page === "fleets" && !fleetId : route.page === page;
        return {
          href: hashFor(page), text, page, icon: pageIcons[page], current,
          className: page === "fleets" && fleetId ? "parent-active" : "",
        };
      });
      if (title === "Mục tiêu") for (const fleet of fleets || []) items.push({
        href: hashFor("fleets", [fleet.id]), text: fleet.name, className: "child", note: fleet.ready + "/" + fleet.desired,
        status: label("phase", fleet.phase),
        tone: badge("phase", fleet.phase)?.tone, title: fleet.name + ": " + label("phase", fleet.phase), current: route.page === "fleets" && route.args[0] === fleet.id,
      });
      patch(items);
    }
  };
}
