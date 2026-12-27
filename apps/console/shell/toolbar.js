import { $, h, button, setText } from "../lib/dom.js";
import { api } from "../lib/api.js";
import { refresh, store } from "../lib/store.js";
import { readDirectory } from "../lib/directory.js";
import { attempt, confirmAction, openDialog, toast } from "../lib/dialog.js";
import { field } from "../lib/form.js";
import { draft, loadSettings } from "../config/draft.js";
import { reviewAndSave } from "../config/changes.js";
import { currentTheme, setTheme, themes } from "../lib/theme.js";
import { parseHash } from "./routes.js";
import { routerState } from "./statusbar.js";

const LAYOUTS = [
  ["1", "Một khung", '<rect x="2.5" y="3.5" width="11" height="9"/>'],
  ["2", "Hai khung", '<rect x="2.5" y="3.5" width="5" height="9"/><rect x="8.5" y="3.5" width="5" height="9"/>'],
  ["3", "Ba khung", '<rect x="2.5" y="3.5" width="4" height="9"/><rect x="7.5" y="3.5" width="6" height="4"/><rect x="7.5" y="8.5" width="6" height="4"/>'],
  ["4", "Bốn khung", '<rect x="2.5" y="3.5" width="5" height="4"/><rect x="8.5" y="3.5" width="5" height="4"/><rect x="2.5" y="8.5" width="5" height="4"/><rect x="8.5" y="8.5" width="5" height="4"/>'],
];

export function closeMenus(except) {
  for (const wrap of document.querySelectorAll(".menu-wrap, .pane-select-wrap")) {
    const list = wrap.querySelector(".menu");
    const trigger = wrap.querySelector("[aria-haspopup]");
    if (!list || list === except) continue;
    list.hidden = true;
    trigger?.setAttribute("aria-expanded", "false");
  }
}

// A menu that closes on outside click or Escape; items are built once and refreshed by the caller.
function menu(trigger, list) {
  trigger.addEventListener("click", (event) => {
    event.stopPropagation();
    const open = list.hidden;
    closeMenus(list);
    list.hidden = !open;
    trigger.setAttribute("aria-expanded", String(open));
  });
  list.addEventListener("click", (event) => event.stopPropagation());
  return {
    close() { list.hidden = true; trigger.setAttribute("aria-expanded", "false"); },
  };
}

export function initToolbar({ onLayout, layout } = {}) {
  const conn = $("#conn-select"), led = $("#conn-led");
  const pause = $("#pause-input"), quick = $("#quick-stop"), save = $("#save-flash");
  const configTrigger = $("#config-menu"), configList = $("#config-menu-list");
  const themeTrigger = $("#theme-menu"), themeList = $("#theme-menu-list");
  const toggles = $(".layout-toggles");

  conn.replaceChildren(h("option", { value: "router" }, "9Router"), h("option", { value: "gateway" }, "AnyDrip"));
  conn.addEventListener("change", () => { location.hash = conn.value === "gateway" ? "#system" : "#router"; });
  $("#refresh").addEventListener("click", () => { refresh(); readDirectory(); loadSettings(true).catch(() => {}); });

  let paused = false, stopped = false, pausedFleets = [];
  pause.addEventListener("click", async () => {
    if (!paused && !(await confirmAction("Tạm dừng nhận yêu cầu", "Yêu cầu mới phải chờ trong hàng đợi cho tới khi bạn cho nhận lại. Yêu cầu đang chạy không bị ảnh hưởng.", "Tạm dừng", false))) return;
    await attempt(pause, () => api("queue", { action: paused ? "resume" : "pause" }), paused ? "Đã nhận lại yêu cầu." : "Đã tạm dừng nhận.");
    refresh();
  });
  quick.addEventListener("click", async () => {
    if (!stopped) {
      if (!(await confirmAction("Dừng nhanh", "Tạm dừng nhận yêu cầu mới và tạm dừng mọi nhóm provider đang chạy. Yêu cầu đang xử lý vẫn chạy tới hết.", "Dừng nhanh"))) return;
      await attempt(quick, async () => {
        const fleets = (store.snapshot?.fleets || []).filter((fleet) => fleet.enabled && fleet.phase !== "paused");
        if (!store.snapshot?.input?.paused) await api("queue", { action: "pause" });
        for (const fleet of fleets) await api("fleets", { action: "pause", id: fleet.id });
        pausedFleets = fleets.map((fleet) => fleet.id);
        stopped = true;
      }, "Đã dừng nhanh. Bấm lại để chạy tiếp.");
    } else {
      await attempt(quick, async () => {
        for (const id of pausedFleets) await api("fleets", { action: "resume", id });
        await api("queue", { action: "resume" });
        pausedFleets = [];
        stopped = false;
      }, "Đã chạy tiếp.");
    }
    refresh();
  });
  save.addEventListener("click", async () => {
    if (!draft.changes().length) return toast("Không có thay đổi chưa ghi.");
    await reviewAndSave();
  });

  // Configuration menu: read all, back up, restore, load defaults into the draft.
  const configItems = [
    ["Đọc tất cả", async () => { await loadSettings(true); toast("Đã đọc lại thông số."); }],
    ["Sao lưu…", async () => {
      const name = field("Tên bộ", h("input", { type: "text" }), "Lưu giá trị đang dùng, không gồm thay đổi chưa ghi.");
      const done = await openDialog({ title: "Sao lưu bộ giá trị", submitLabel: "Lưu", cancelLabel: "Bỏ qua", body: name.root, submit: async () => {
        if (!name.input.value.trim()) throw Error("Chưa nhập tên.");
        await api("presets", { action: "save", name: name.input.value.trim() });
      } });
      if (done) toast("Đã lưu bộ giá trị.");
    }],
    ["Khôi phục…", () => { location.hash = "#presets"; }],
    ["Tải mặc định", async () => {
      if (!draft.ready) return toast("Chưa đọc được thông số.", "error");
      if (!(await confirmAction("Tải mặc định", "Đưa mọi thông số khác mặc định về giá trị mặc định trong bản sửa. Chưa ghi vào cấu hình cho tới khi bạn bấm Xem và ghi.", "Tải mặc định"))) return;
      for (const spec of draft.schema.settings) if (!draft.isDefault(spec.key)) draft.set(spec.key, spec.default);
      toast("Đã đưa giá trị mặc định vào bản sửa. Xem lại rồi ghi.");
    }],
  ];
  configList.replaceChildren(...configItems.map(([text, run]) => button(text, async () => { closeMenus(); await run(); }, { role: "menuitem" })));
  menu(configTrigger, configList);

  // Theme menu: the three looks, with a tick on the active one.
  const themeButtons = themes.map(([value, text]) => button(text, () => { setTheme(value); closeMenus(); paintTheme(); }, { role: "menuitemradio" }));
  themeList.replaceChildren(...themeButtons);
  const paintTheme = () => themeButtons.forEach((node, index) => node.setAttribute("aria-checked", String(themes[index][0] === currentTheme())));
  paintTheme();
  menu(themeTrigger, themeList);

  // Layout switches: how many panes the workspace shows side by side, like the drive tool.
  const layoutButtons = LAYOUTS.map(([value, title, icon]) => {
    const node = h("button", { type: "button", class: "layout-toggle", title, "aria-label": title, "aria-pressed": "false" },
      h("span", { "aria-hidden": "true" }));
    node.firstChild.innerHTML = '<svg viewBox="0 0 16 16">' + icon + "</svg>";
    node.addEventListener("click", () => onLayout?.(Number(value)));
    return node;
  });
  toggles.replaceChildren(...layoutButtons);

  document.addEventListener("click", () => closeMenus());
  document.addEventListener("keydown", (event) => { if (event.key === "Escape") closeMenus(); });

  let endpoints = "";
  return function update(store) {
    const snapshot = store.snapshot;
    const state = routerState(snapshot?.router);
    led.className = "led " + (store.connected === false ? "error" : state?.tone || "");
    if (snapshot) {
      const routerHost = (() => { try { return new URL(snapshot.router?.url || "http://127.0.0.1:20128").host; } catch { return "127.0.0.1:20128"; } })();
      const gatewayHost = (() => { try { return new URL(snapshot.input?.baseUrl || location.origin).host; } catch { return location.host; } })();
      const next = routerHost + "|" + gatewayHost;
      if (next !== endpoints) {
        endpoints = next;
        conn.replaceChildren(h("option", { value: "router" }, "9Router · " + routerHost), h("option", { value: "gateway" }, "AnyDrip · " + gatewayHost));
      }
    }
    conn.value = parseHash().page === "system" ? "gateway" : "router";
    paused = !!snapshot?.input?.paused;
    setText(pause, paused ? "Nhận lại yêu cầu" : "Tạm dừng nhận");
    pause.disabled = store.connected === false;
    setText(quick, stopped ? "Chạy tiếp" : "Dừng nhanh");
    quick.disabled = store.connected === false;
    save.disabled = store.connected === false;
    const count = String(layout?.() ?? 1);
    layoutButtons.forEach((node, index) => node.setAttribute("aria-pressed", String(LAYOUTS[index][0] === count)));
  };
}
