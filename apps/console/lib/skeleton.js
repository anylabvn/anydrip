import { h } from "./dom.js";

const bar = (className) => h("div", { class: "skeleton " + className });
const cards = () => h("div", { class: "skeleton-cards" }, Array.from({ length: 6 }, () => h("div", { class: "skeleton skeleton-card" })));
const rows = (count) => h("div", { class: "skeleton-table" }, Array.from({ length: count }, () => h("div", { class: "skeleton-tr" },
  bar("skeleton-cell w1"), bar("skeleton-cell w2"), bar("skeleton-cell w3"), bar("skeleton-cell w4"))));

// Quiet placeholder shaped like the page that is about to arrive: cards for dashboards, rows for lists.
export function skeletonPage(kind = "cards") {
  return h("div", { class: "skeleton-page", role: "status", "aria-label": "Đang tải số liệu" },
    h("span", { class: "sr-only" }, "Đang tải số liệu…"),
    h("div", { class: "skeleton-pills", "aria-hidden": "true" }, bar("skeleton-pill"), bar("skeleton-pill"), bar("skeleton-pill")),
    h("div", { class: "skeleton-body", "aria-hidden": "true" },
      kind === "table"
        ? [h("div", { class: "skeleton-toolbar" }, bar("skeleton-input"), bar("skeleton-input short"), bar("skeleton-input short")), rows(9)]
        : [cards(), h("div", { class: "skeleton-section" }, bar("skeleton-line"), rows(3))]));
}
