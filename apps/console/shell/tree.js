import { h, reorder, setText } from "../lib/dom.js";
import { badge, label } from "../lib/labels.js";
import { hashFor, parseHash } from "./routes.js";

export const sections = [
  ["Giám sát", [["overview", "Tổng quan"], ["input", "Relay đầu vào"], ["router", "9Router"], ["output", "Relay đầu ra"], ["requests", "Yêu cầu"], ["charts", "Biểu đồ"]]],
  ["Mục tiêu", [["fleets", "Nhóm provider"], ["optimize", "Phương án tối ưu"]]],
  ["Proxy", [["supply", "Cung cấp proxy"], ["inventory", "Danh sách proxy"], ["sources", "Nguồn proxy"]]],
  ["Chẩn đoán", [["trace", "Theo vết yêu cầu"], ["events", "Sự kiện"]]],
  ["Cấu hình", [["config", "Tất cả thông số"]]],
  ["Hệ thống", [["system", "Ứng dụng và 9Router"]]],
];

// Builds one keyed list of links; called again it only patches what changed.
function childList(parent) {
  const known = new Map();
  return (items) => {
    const nodes = items.map((item) => {
      let node = known.get(item.href);
      if (!node) {
        node = h("a", { href: item.href, class: "leaf " + (item.className || "") }, h("span"), h("small"));
        known.set(item.href, node);
      }
      setText(node.firstChild, item.text);
      setText(node.lastChild, item.note || "");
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

export function createTree(root) {
  const lists = new Map();
  root.replaceChildren(...sections.map(([title, pages], index) => {
    const list = h("div", { class: "leaves" });
    lists.set(title, { pages, update: childList(list) });
    const head = h("button", { type: "button", class: "nav-head", "aria-expanded": "true" },
      h("span", { class: "chev", "aria-hidden": "true" }, "▾"), h("span", { class: "num" }, String(index + 1)), h("span", { class: "name" }, title));
    head.addEventListener("click", () => {
      const open = head.getAttribute("aria-expanded") === "true";
      head.setAttribute("aria-expanded", String(!open));
      list.hidden = open;
    });
    return h("section", { class: "nav-group", "aria-label": title }, head, list);
  }));

  return function update({ fleets }) {
    const route = parseHash();
    for (const [title, { pages, update: patch }] of lists) {
      const items = pages.map(([page, text]) => ({
        href: hashFor(page), text,
        current: route.page === page && (page !== "config" && page !== "fleets" ? true : !route.args.length || (page === "fleets" && route.args[0] === "config")),
      }));
      if (title === "Mục tiêu") for (const fleet of fleets || []) items.push({
        href: hashFor("fleets", [fleet.id]), text: fleet.name, className: "child", note: fleet.ready + "/" + fleet.desired,
        tone: badge("phase", fleet.phase)?.tone, title: fleet.name + ": " + label("phase", fleet.phase), current: route.page === "fleets" && route.args[0] === fleet.id,
      });
      if (title === "Cấu hình") items.push({ href: "#presets", text: "Bộ giá trị và JSON", current: route.page === "presets" });
      patch(items);
    }
  };
}
