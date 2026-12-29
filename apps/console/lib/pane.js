import { h, button } from "./dom.js";
import { icon } from "./icons.js";

export function pane(title, { links = [], tools = [], className = "" } = {}, ...body) {
  return h("section", { class: ("pane " + className).trim(), "aria-label": title },
    h("header", null, h("h2", null, title), h("div", { class: "pane-tools" }, tools, links)),
    h("div", { class: "pane-body" }, body));
}
// A page whose only content is one table needs no second heading; the body scrolls so the header sticks.
export const sheet = (label, body) => h("section", { class: "pane grow", "aria-label": label }, h("div", { class: "pane-body" }, body));
export const link = (label, href, title) => h("a", { href, title }, label);

// A full empty state: icon, a short title, one sentence and the next actions (plus an optional hint line).
export function emptyState({ icon: iconName = "inbox", title = "", text = "", actions = [], hint = null, tone = "", role = null } = {}) {
  return h("div", { class: "empty empty-rich" + (tone ? " tone-" + tone : ""), role },
    h("span", { class: "empty-icon" }, icon(iconName, 20)),
    title ? h("b", { class: "empty-title" }, title) : null,
    text ? h("span", { class: "empty-text" }, text) : null,
    hint ? h("span", { class: "empty-hint" }, hint) : null,
    actions.length ? h("span", { class: "empty-action" }, actions) : null);
}

// A failed read: what failed, what to do next, and a way to try again.
export function errorState(message, { title = "Không đọc được dữ liệu", retry = null, retryLabel = "Thử lại", fix = null, fixLabel = "Mở Cấu hình" } = {}) {
  return emptyState({
    icon: "alertCircle", title, text: message, tone: "error", role: "alert",
    actions: [retry && button(retryLabel, retry), fix && link(fixLabel, fix)].filter(Boolean),
  });
}
