import { h, button, setText } from "../lib/dom.js";
import { fullTime, ms, num } from "../lib/format.js";
import { memberName, proxyAddress } from "../lib/directory.js";
import { eventText } from "../lib/event-text.js";
import { label, options } from "../lib/labels.js";
import { api } from "../lib/api.js";
import { every } from "../lib/poll.js";
import { attempt } from "../lib/dialog.js";
import { sheet, link } from "../lib/pane.js";
import { store } from "../lib/store.js";
import { createPill } from "../lib/cards.js";
import { createTabs } from "../lib/tabs.js";
import { configHref, traceHref } from "../shell/routes.js";
import { eventTable } from "./event-table.js";

const PAGE = 200, KEPT = 2000, READ_MS = 2000, TYPING_MS = 250;
const names = ["level", "area", "fleet", "text", "trace", "provider", "proxy"];
const modes = [["all", "Mọi mức"], ["error", "Lỗi"], ["warn", "Cảnh báo"], ["info", "Thông tin"]];

export function mount({ route }) {
  let filter = {}, rows = [], waiting = [], next = null, following = true, turn = 0, timer;
  const table = eventTable({ onOpen: explain });
  const count = h("span", { class: "note" });
  const detail = h("aside", { class: "param-help" });
  const pills = { error: createPill("Lỗi"), warn: createPill("Cảnh báo"), info: createPill("Thông tin") };
  const search = h("input", { type: "search", placeholder: "Tìm trong nội dung", "aria-label": "Tìm trong nội dung", oninput: () => { clearTimeout(timer); timer = setTimeout(() => change("text", search.value.trim()), TYPING_MS); } });
  const select = (name, text, items) => h("select", { "aria-label": text, onchange: (event) => change(name, event.target.value) }, h("option", { value: "" }, text), items.map((item) => h("option", { value: item.value }, item.label)));
  const area = select("area", "Mọi nơi", options("area", ["request", "tunnel", "trace", "router", "supply", "fleet", "system"])), fleet = select("fleet", "Mọi nhóm", []);
  const nav = createTabs(modes.map(([id, text]) => ({ id, label: text, onSelect: (picked) => change("level", picked === "all" ? "" : picked) })), { label: "Lọc theo mức" });
  const chips = h("span", { class: "chips" });
  const follow = button("Tạm dừng cập nhật", () => {
    following = !following;
    if (following) { rows = waiting.concat(rows).slice(0, KEPT); waiting = []; table.root.scrollTop = 0; }
    show();
  });
  const older = button("Tải thêm cũ hơn", (event) => attempt(event.currentTarget, async () => {
    const mine = turn, data = await read({ before: next });
    if (mine !== turn) return;
    rows = rows.concat(data.rows);
    next = data.next;
    show();
  }));

  const read = (extra = {}) => api("events", { filter, limit: PAGE, ...extra });
  function change(name, value) {
    if (value) filter[name] = value;
    else delete filter[name];
    restart();
  }
  function restart() {
    turn++;
    rows = [];
    waiting = [];
    next = null;
    nav.set(filter.level || "all");
    showChips();
    poll();
  }
  async function poll() {
    const mine = turn;
    try {
      const data = await read();
      if (mine !== turn) return;
      const known = new Set([...waiting, ...rows].map((row) => row.id));
      const fresh = data.rows.filter((row) => !known.has(row.id));
      // A full page of unknown rows means some were missed in between, so start again from the newest.
      if (!rows.length || fresh.length === PAGE) { rows = data.rows; waiting = []; next = data.next; }
      else if (following) rows = fresh.concat(rows).slice(0, KEPT);
      else waiting = fresh.concat(waiting);
      show();
    } catch (error) {
      if (mine === turn && !error.offline) table.update(rows, "Không đọc được: " + error.message);
    }
  }
  function show() {
    table.update(rows, Object.keys(filter).length ? "Không có sự kiện nào khớp bộ lọc." : "Chưa có sự kiện nào.");
    follow.textContent = following ? "Tạm dừng cập nhật" : "Cập nhật tiếp" + (waiting.length ? " (" + num(waiting.length) + " mới)" : "");
    follow.setAttribute("aria-pressed", String(!following));
    older.hidden = next == null || rows.length >= KEPT;
    setText(count, num(rows.length) + " sự kiện" + (following ? ", tự cập nhật" : ", đang dừng"));
    for (const [level, pill] of Object.entries(pills)) {
      const total = rows.filter((row) => row.level === level).length;
      pill.set({ text: num(total), tone: total ? level : "" });
    }
  }
  // Filters without their own control (arrived from a link) are shown as removable chips.
  function showChips() {
    const text = { trace: "Yêu cầu", provider: "Provider", proxy: "Proxy" };
    chips.replaceChildren(...Object.keys(text).filter((name) => filter[name]).map((name) => button(text[name] + ": " + (name === "provider" ? memberName(filter[name]) : name === "proxy" ? proxyAddress(filter[name]) : filter[name]) + "  ×", () => change(name, ""), { "aria-label": "Bỏ lọc " + text[name] })));
  }
  function explain(row) {
    table.select(row.id);
    const facts = [["Lúc", fullTime(row.at)], ["Tên", row.event || row.name], ["Nơi", label("area", row.area)], ["Ứng dụng", row.harness], ["Provider", row.provider && memberName(row.provider)], ["Proxy", proxyAddress(row.proxy)], ["Đích", row.target], ["Mã lỗi", row.error], ["HTTP", row.status], ["Mất", ms(row.ms ?? row.totalMs ?? row.setupMs)]].filter(([, value]) => value);
    detail.replaceChildren(h("b", null, eventText(row)), h("div", { class: "note" }, facts.map(([name, value]) => name + ": " + value).join(". ") + ". ", row.trace && link("Xem đường đi của yêu cầu", traceHref(row.trace))));
  }
  function fillFleets() {
    const known = new Set([...fleet.options].map((option) => option.value));
    for (const item of store.snapshot?.fleets || []) if (!known.has(item.id)) fleet.append(h("option", { value: item.id }, item.name));
    if (fleet.value !== (filter.fleet || "")) fleet.value = filter.fleet || "";
  }
  function open(nextRoute) {
    filter = Object.fromEntries(names.map((name) => [name, nextRoute.query.get(name)]).filter(([, value]) => value));
    search.value = filter.text || "";
    area.value = filter.area || "";
    fillFleets();
    detail.replaceChildren(h("span", { class: "note" }, "Chọn một dòng để xem đủ nội dung."));
    restart();
  }
  open(route);
  const stop = every(READ_MS, poll);
  return {
    title: "Sự kiện",
    links: [link("Cấu hình lưu nhật ký", configHref("system"))],
    root: h("div", { class: "full events-page" },
      h("p", { class: "page-note" }, "Mọi bước của relay ghi lại ở đây, mới nhất ở trên. Chọn một dòng để xem đủ nội dung và mở đường đi của yêu cầu."),
      h("div", { class: "pills" }, pills.error.node, pills.warn.node, pills.info.node),
      h("div", { class: "tabs-row" }, nav.root, h("span", { class: "spacer" }), count),
      h("div", { class: "toolbar" }, search, area, fleet, chips, h("span", { class: "spacer" }), older, follow),
      sheet("Sự kiện, mới nhất ở trên", table.root), detail),
    update: fillFleets,
    route(nextRoute) { open(nextRoute); return true; },
    destroy() { stop(); clearTimeout(timer); turn++; },
  };
}
