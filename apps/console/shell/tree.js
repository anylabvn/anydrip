import { h, reorder, setText } from "../lib/dom.js";
import { badge, label } from "../lib/labels.js";
import { hashFor, parseHash } from "./routes.js";

const sections = [
  ["Giám sát", [["overview", "Tổng quan"], ["input", "Relay đầu vào"], ["router", "9Router"], ["output", "Relay đầu ra"], ["requests", "Yêu cầu"]]],
  ["Mục tiêu", [["fleets", "Nhóm provider"]]],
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
  const brand = h("a", { class: "brand", href: "#overview" }, h("img", { src: "/anylab-logo.png", alt: "" }), h("span", null, "AnyDrip"));
  root.append(brand, ...sections.map(([title, pages]) => {
    const list = h("div", { class: "leaves" });
    lists.set(title, { pages, update: childList(list) });
    return h("section", { "aria-label": title }, h("h2", null, title), list);
  }));

  return function update({ fleets, schema, draft }) {
    const route = parseHash();
    for (const [title, { pages, update: patch }] of lists) {
      const items = pages.map(([page, text]) => ({ href: hashFor(page), text, current: route.page === page && (!["config", "fleets"].includes(page) || !route.args.length) }));
      if (title === "Mục tiêu") for (const fleet of fleets || []) items.push({
        href: hashFor("fleets", [fleet.id]), text: fleet.name, className: "child", note: fleet.ready + "/" + fleet.desired,
        tone: badge("phase", fleet.phase)?.tone, title: fleet.name + ": " + label("phase", fleet.phase), current: route.page === "fleets" && route.args[0] === fleet.id,
      });
      if (title === "Cấu hình" && schema) {
        for (const area of schema.areas) {
          const here = route.page === "config" && route.args[0] === area.id;
          const changed = draft.countIn(area.id);
          items.push({ href: hashFor("config", [area.id]), text: area.title, className: "child", note: changed ? changed + " sửa" : "", current: here && !route.query.get("group") });
          if (here) for (const group of schema.groups.filter((item) => item.area === area.id)) items.push({
            href: hashFor("config", [area.id], { group: group.id }), text: group.title, className: "grandchild", current: route.query.get("group") === group.id,
          });
        }
        items.push({ href: "#presets", text: "Bộ giá trị và JSON", current: route.page === "presets" });
      }
      patch(items);
    }
  };
}
