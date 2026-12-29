import { h, setText } from "./dom.js";
import { icon } from "./icons.js";
import { finishClosingDialogs, trapFocus } from "./dialog.js";
import { fold } from "./format.js";
import { directory } from "./directory.js";
import { store } from "./store.js";
import { sections, pageIcons, pageHints, pageKeywords } from "../shell/tree.js";
import { hashFor, fleetHref } from "../shell/routes.js";

const RECENT_KEY = "anydrip.command.recent";
const readRecent = () => { try { return JSON.parse(localStorage.getItem(RECENT_KEY) || "[]"); } catch { return []; } };
const remember = (id) => {
  const next = [id, ...readRecent().filter((item) => item !== id)].slice(0, 5);
  try { localStorage.setItem(RECENT_KEY, JSON.stringify(next)); } catch { /* private mode */ }
};

// Command palette: jump to any page or fleet, or run a global action. Ctrl/Cmd+K opens it.
// The dialog is built on open and removed on close, so only one dialog is ever in the page.
// The input is a combobox that owns the listbox through aria-activedescendant, so focus never leaves it.
export function createCommandPalette({ actions = [] }) {
  let dialog = null, input = null, list = null, live = null, release = null;
  let shown = [], active = 0, open = false, previous = null;

  function collect() {
    const pages = sections.flatMap(([group, entries]) => entries.map(([page, text]) => ({
      id: "page:" + page, group, title: text, hint: pageHints[page] || "", keywords: pageKeywords[page] || "",
      icon: pageIcons[page] || "dot", run: () => { location.hash = hashFor(page); },
    })));
    const fleets = (directory.fleets || store.snapshot?.fleets || []).map((fleet) => ({
      id: "fleet:" + fleet.id, group: "Nhóm provider", title: fleet.name, hint: fleet.ready + " / " + fleet.desired + " sẵn sàng",
      keywords: "nhom provider fleet " + fleet.name, icon: "fleets", run: () => { location.hash = fleetHref(fleet.id); },
    }));
    const extras = actions.map((action) => ({ ...action, group: "Lệnh", icon: action.icon || "spark" }));
    return [...pages, ...fleets, ...extras];
  }

  // Keeps each group together so a section heading never repeats when results are ranked.
  function groupOrder(items) {
    const order = [], buckets = new Map();
    for (const item of items) {
      if (!buckets.has(item.group)) { buckets.set(item.group, []); order.push(item.group); }
      buckets.get(item.group).push(item);
    }
    return order.flatMap((group) => buckets.get(group));
  }

  function score(item, words) {
    const text = fold([item.title, item.hint, item.group, item.keywords || ""].join(" "));
    if (!words.every((word) => text.includes(word))) return -1;
    const title = fold(item.title);
    return words.every((word) => title.includes(word)) ? 2 : 1;
  }

  function optionId(index) { return "command-opt-" + index; }

  function paint() {
    const query = input.value.trim();
    const words = fold(query).split(/\s+/).filter(Boolean);
    if (!words.length) {
      const recent = readRecent();
      const all = collect();
      const picked = recent.map((id) => all.find((item) => item.id === id)).filter(Boolean).map((item) => ({ ...item, group: "Gần đây" }));
      shown = picked.length ? [...picked, ...all.filter((item) => !picked.some((recentItem) => recentItem.id === item.id))] : all;
    } else {
      shown = groupOrder(collect().map((item) => ({ item, rank: score(item, words) })).filter((entry) => entry.rank >= 0)
        .sort((a, b) => b.rank - a.rank).map((entry) => entry.item));
    }
    active = Math.min(active, Math.max(0, shown.length - 1));
    if (!shown.length) {
      list.replaceChildren(h("div", { class: "command-empty", role: "status" },
        h("b", null, "Không có trang, nhóm hay lệnh nào khớp “" + query + "”."),
        h("span", null, "Thử từ khóa khác, hoặc xóa nội dung để xem mọi trang và lệnh.")));
      input.removeAttribute("aria-activedescendant");
      setText(live, "Không có kết quả.");
      return;
    }
    const nodes = [];
    let group = "";
    shown.forEach((item, index) => {
      if (item.group !== group) {
        group = item.group;
        nodes.push(h("div", { class: "command-group", role: "presentation" }, group));
      }
      const node = h("div", { id: optionId(index), class: "command-item" + (index === active ? " active" : ""), role: "option", "aria-selected": String(index === active), "data-index": String(index) },
        icon(item.icon, 16), h("span", { class: "cmd-title" }, item.title), item.hint ? h("span", { class: "cmd-hint" }, item.hint) : null, item.kbd ? h("kbd", null, item.kbd) : null);
      node.addEventListener("mousemove", () => { if (active !== index) { active = index; paintActive(); } });
      node.addEventListener("click", () => run(index));
      nodes.push(node);
    });
    list.replaceChildren(...nodes);
    paintActive();
    setText(live, shown.length + " kết quả.");
  }

  function paintActive() {
    for (const node of list.querySelectorAll(".command-item")) {
      const on = Number(node.dataset.index) === active;
      node.classList.toggle("active", on);
      node.setAttribute("aria-selected", String(on));
      if (on) {
        node.scrollIntoView({ block: "nearest" });
        input.setAttribute("aria-activedescendant", node.id);
      }
    }
  }

  function run(index) {
    const item = shown[index];
    if (!item) return;
    remember(item.id);
    const before = location.hash;
    close();
    item.run();
    if (location.hash !== before) requestAnimationFrame(() => {
      if (!document.querySelector("dialog[open]")) document.getElementById("main")?.focus({ preventScroll: true });
    });
  }

  function build() {
    input = h("input", {
      type: "text", id: "command-input", placeholder: "Nhảy tới trang, nhóm hoặc chạy một lệnh…", autocomplete: "off", spellcheck: "false",
      role: "combobox", "aria-expanded": "true", "aria-controls": "command-list", "aria-autocomplete": "list", "aria-label": "Tìm kiếm và lệnh",
    });
    list = h("div", { class: "command-list", id: "command-list", role: "listbox", "aria-label": "Kết quả", tabindex: "-1" });
    live = h("span", { class: "sr-only", role: "status", "aria-live": "polite" });
    dialog = h("dialog", { class: "command", id: "command-dialog", "aria-labelledby": "command-title" },
      h("div", { class: "command-box" },
        h("h2", { id: "command-title", class: "sr-only" }, "Tìm kiếm và lệnh"),
        h("div", { class: "command-input" }, h("span", { class: "command-icon", "aria-hidden": "true" }, icon("search", 18)), input, h("kbd", null, "Esc")),
        list, live,
        h("div", { class: "command-foot" },
          h("span", null, h("kbd", null, "↑"), h("kbd", null, "↓"), " chọn"),
          h("span", null, h("kbd", null, "↵"), " mở"),
          h("span", null, h("kbd", null, "Esc"), " đóng"))));
    input.addEventListener("input", () => { active = 0; paint(); });
    input.addEventListener("keydown", (event) => {
      if (event.key === "ArrowDown") { event.preventDefault(); active = Math.min(shown.length - 1, active + 1); paintActive(); }
      else if (event.key === "ArrowUp") { event.preventDefault(); active = Math.max(0, active - 1); paintActive(); }
      else if (event.key === "Enter") { event.preventDefault(); run(active); }
    });
    dialog.addEventListener("click", (event) => { if (event.target === dialog) close(); });
    dialog.addEventListener("close", () => {
      release?.();
      release = null;
      open = false;
      dialog.remove();
      dialog = null;
      if (document.activeElement === document.body || !document.activeElement) {
        if (previous?.isConnected) previous.focus({ preventScroll: true });
        else document.getElementById("main")?.focus({ preventScroll: true });
      }
    });
    document.body.append(dialog);
  }

  function show() {
    if (open) return;
    finishClosingDialogs();
    open = true;
    active = 0;
    previous = document.activeElement instanceof HTMLElement ? document.activeElement : null;
    build();
    paint();
    dialog.showModal();
    release = trapFocus(dialog, { onEscape: () => close() });
    input.focus();
  }
  function close() {
    if (!open || !dialog) return;
    open = false;
    dialog.close();
  }
  return { open: show, close, toggle: () => (open ? close() : show()) };
}
