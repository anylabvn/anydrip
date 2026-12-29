import { $, h, button, setText } from "../lib/dom.js";
import { icon } from "../lib/icons.js";
import { api } from "../lib/api.js";
import { refresh, store } from "../lib/store.js";
import { readDirectory } from "../lib/directory.js";
import { attempt, confirmAction, focusables, openDialog, prefersReducedMotion, toast } from "../lib/dialog.js";
import { field } from "../lib/form.js";
import { draft, loadSettings } from "../config/draft.js";
import { reviewAndSave } from "../config/changes.js";
import { currentTheme, setTheme, themes, currentDensity, setDensity } from "../lib/theme.js";
import { parseHash } from "./routes.js";
import { routerState } from "./statusbar.js";

const LAYOUTS = [
  ["1", "Một khung", '<rect x="2.5" y="3.5" width="11" height="9" rx="1"/>'],
  ["2", "Hai khung", '<rect x="2.5" y="3.5" width="5" height="9" rx="1"/><rect x="8.5" y="3.5" width="5" height="9" rx="1"/>'],
  ["3", "Ba khung", '<rect x="2.5" y="3.5" width="4" height="9" rx="1"/><rect x="7.5" y="3.5" width="6" height="4" rx="1"/><rect x="7.5" y="8.5" width="6" height="4" rx="1"/>'],
  ["4", "Bốn khung", '<rect x="2.5" y="3.5" width="5" height="4" rx="1"/><rect x="8.5" y="3.5" width="5" height="4" rx="1"/><rect x="2.5" y="8.5" width="5" height="4" rx="1"/><rect x="8.5" y="8.5" width="5" height="4" rx="1"/>'],
];
const areaPage = { router: "#router", supply: "#supply", fleet: "#fleets", system: "#system", input: "#input", output: "#output" };
const themeIcons = { light: "sun", dark: "moon", system: "monitor" };

export function closeMenus(except, { restoreFocus = false } = {}) {
  for (const wrap of document.querySelectorAll(".menu-wrap, .pane-select-wrap")) {
    const list = wrap.querySelector(".menu");
    const trigger = wrap.querySelector("[aria-haspopup]");
    if (!list || list === except) continue;
    const hadFocus = list.contains(document.activeElement);
    list.hidden = true;
    trigger?.setAttribute("aria-expanded", "false");
    if (restoreFocus && hadFocus) trigger?.focus();
  }
  const pop = $("#problems-pop");
  if (pop && !pop.hidden && except !== pop) {
    const hadFocus = pop.contains(document.activeElement);
    pop.hidden = true;
    $("#problems-button")?.setAttribute("aria-expanded", "false");
    if (restoreFocus && hadFocus) $("#problems-button")?.focus();
  }
}

const menuItems = (list) => [...list.querySelectorAll('[role^="menuitem"]')].filter((node) => !node.disabled && !node.hidden);

// A menu button following the WAI-ARIA APG pattern: opens on click/Enter/Space/ArrowDown,
// ArrowUp opens on the last item, arrows/Home/End move between items, Escape closes and returns focus.
function menu(trigger, list) {
  const open = (focus = "first") => {
    closeMenus(list);
    list.hidden = false;
    trigger.setAttribute("aria-expanded", "true");
    const items = menuItems(list);
    (focus === "last" ? items.at(-1) : items[0])?.focus();
  };
  const close = (restore = false) => {
    list.hidden = true;
    trigger.setAttribute("aria-expanded", "false");
    if (restore) trigger.focus();
  };
  trigger.addEventListener("click", (event) => {
    event.stopPropagation();
    if (list.hidden) open("first"); else close();
  });
  trigger.addEventListener("keydown", (event) => {
    if (event.key === "ArrowDown") { event.preventDefault(); open("first"); }
    else if (event.key === "ArrowUp") { event.preventDefault(); open("last"); }
    else if (event.key === "Escape" && !list.hidden) { event.preventDefault(); close(true); }
  });
  list.addEventListener("click", (event) => event.stopPropagation());
  list.addEventListener("keydown", (event) => {
    const items = menuItems(list);
    const index = items.indexOf(document.activeElement);
    if (event.key === "ArrowDown") { event.preventDefault(); items[(index + 1 + items.length) % items.length]?.focus(); }
    else if (event.key === "ArrowUp") { event.preventDefault(); items[(index - 1 + items.length) % items.length]?.focus(); }
    else if (event.key === "Home") { event.preventDefault(); items[0]?.focus(); }
    else if (event.key === "End") { event.preventDefault(); items.at(-1)?.focus(); }
    else if (event.key === "Escape") { event.preventDefault(); event.stopPropagation(); close(true); }
    else if (event.key === "Tab") {
      event.preventDefault();
      close();
      const all = focusables(document).filter((node) => !list.contains(node));
      const index = all.indexOf(trigger);
      (event.shiftKey ? all[index - 1] : all[index + 1])?.focus();
      if (!document.activeElement || document.activeElement === document.body) trigger.focus();
    }
  });
  return { close, open };
}

export function initToolbar({ onLayout, layout, onCommand, onShortcuts, onSidebar } = {}) {
  const conn = $("#conn-select"), led = $("#conn-led"), live = $("#live-chip"), liveText = $("#live-text");
  const pause = $("#pause-input"), quick = $("#quick-stop"), save = $("#save-flash");
  const saveCount = h("span", { class: "count-dot", id: "save-count", hidden: true });
  const configTrigger = $("#config-menu"), configList = $("#config-menu-list");
  const themeTrigger = $("#theme-menu"), themeList = $("#theme-menu-list");
  const problemsButton = $("#problems-button"), problemsPop = $("#problems-pop");
  const toggles = $(".layout-toggles");

  // Icons and labels of the global actions. The label also names the button when the text is hidden on narrow screens.
  // The signature keeps the poll from rebuilding the same icon and label every second.
  const setAction = (node, iconName, label, count) => {
    const signature = iconName + "|" + label;
    if (node.actionSignature !== signature) {
      node.actionSignature = signature;
      node.replaceChildren(...[icon(iconName, 16), h("span", { class: "label" }, label), count].filter(Boolean));
    }
    node.setAttribute("aria-label", label);
  };
  setAction(pause, "pause", "Tạm dừng nhận");
  setAction(quick, "zap", "Dừng nhanh");
  setAction(save, "save", "Ghi cấu hình", saveCount);
  configTrigger.replaceChildren(icon("sliders", 16), h("span", { class: "label" }, "Cấu hình"), h("span", { class: "caret", "aria-hidden": "true" }, icon("chevronDown", 14)));
  themeTrigger.replaceChildren(icon(themeIcons[currentTheme()] || "sun", 16));
  problemsButton.replaceChildren(icon("bell", 16), h("span", { class: "badge-count", hidden: true }));
  $("#shortcuts-button")?.replaceChildren(icon("keyboard", 16));
  $("#sidebar-toggle")?.replaceChildren(icon("panel", 16));
  const densityButton = $("#density-toggle");
  const paintDensity = () => {
    if (!densityButton) return;
    const compact = currentDensity() === "compact";
    densityButton.replaceChildren(icon("density", 16));
    densityButton.setAttribute("aria-pressed", String(compact));
    densityButton.setAttribute("aria-label", compact ? "Mật độ bảng: gọn" : "Mật độ bảng: thoáng");
    densityButton.title = compact ? "Mật độ bảng: gọn (bấm để chuyển thoáng)" : "Mật độ bảng: thoáng (bấm để chuyển gọn)";
  };
  densityButton?.addEventListener("click", () => setDensity(currentDensity() === "compact" ? "comfortable" : "compact"));
  window.addEventListener("anydrip:density", paintDensity);
  paintDensity();
  const searchIcon = $(".search-icon");
  if (searchIcon) searchIcon.replaceChildren(icon("search", 16));
  $("#refresh")?.replaceChildren(icon("refresh", 16));

  conn.replaceChildren(h("option", { value: "router" }, "9Router"), h("option", { value: "gateway" }, "AnyDrip"));
  conn.title = "Chọn nguồn dữ liệu để xem";
  conn.addEventListener("change", () => { location.hash = conn.value === "gateway" ? "#system" : "#router"; });
  const refreshButton = $("#refresh");
  refreshButton.addEventListener("click", () => {
    refresh(); readDirectory(); loadSettings(true).catch(() => {});
    if (prefersReducedMotion()) return;
    refreshButton.classList.remove("spinning");
    void refreshButton.offsetWidth;
    refreshButton.classList.add("spinning");
    clearTimeout(refreshButton.spinTimer);
    refreshButton.spinTimer = setTimeout(() => refreshButton.classList.remove("spinning"), 700);
  });
  $("#sidebar-toggle")?.addEventListener("click", () => onSidebar?.());
  $("#command-open")?.addEventListener("click", () => onCommand?.());
  $("#shortcuts-button")?.addEventListener("click", () => onShortcuts?.());

  let paused = false, stopped = false, pausedFleets = [];
  pause.addEventListener("click", async () => {
    if (!paused && !(await confirmAction("Tạm dừng nhận yêu cầu", "Yêu cầu mới phải chờ trong hàng đợi cho tới khi bạn cho nhận lại.", "Tạm dừng", false, {
      details: ["Yêu cầu mới xếp hàng chờ, chưa bị từ chối.", "Yêu cầu đang chạy không bị ảnh hưởng.", "Có thể nhận lại bất cứ lúc nào bằng nút Nhận lại yêu cầu."],
    }))) return;
    const next = paused ? "resume" : "pause";
    await attempt(pause, () => api("queue", { action: next }), paused ? "Đã nhận lại yêu cầu." : "Đã tạm dừng nhận.", {
      label: "Hoàn tác",
      run: async () => {
        await api("queue", { action: next === "pause" ? "resume" : "pause" });
        toast(next === "pause" ? "Đã nhận lại yêu cầu." : "Đã tạm dừng nhận.");
        refresh();
      },
    });
    refresh();
  });
  quick.addEventListener("click", async () => {
    if (!stopped) {
      if (!(await confirmAction("Dừng nhanh", "Tạm dừng nhận yêu cầu mới và tạm dừng mọi nhóm provider đang chạy.", "Dừng nhanh", true, {
        details: ["Yêu cầu mới phải chờ trong hàng đợi.", "Mọi nhóm provider đang chạy bị tạm dừng.", "Yêu cầu đang xử lý vẫn chạy tới hết.", "Có thể chạy tiếp bằng nút Chạy tiếp."],
      }))) return;
      await attempt(quick, async () => {
        const fleets = (store.snapshot?.fleets || []).filter((fleet) => fleet.enabled && fleet.phase !== "paused");
        if (!store.snapshot?.input?.paused) await api("queue", { action: "pause" });
        for (const fleet of fleets) await api("fleets", { action: "pause", id: fleet.id });
        pausedFleets = fleets.map((fleet) => fleet.id);
        stopped = true;
      }, "Đã dừng nhanh. Bấm lại để chạy tiếp.", {
        label: "Hoàn tác",
        run: async () => {
          for (const id of pausedFleets) await api("fleets", { action: "resume", id });
          await api("queue", { action: "resume" });
          pausedFleets = [];
          stopped = false;
          toast("Đã chạy tiếp.");
          refresh();
        },
      });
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
    ["Đọc tất cả", "refresh", async () => { await loadSettings(true); toast("Đã đọc lại thông số."); }],
    ["Sao lưu…", "save", async () => {
      const name = field("Tên bộ", h("input", { type: "text", placeholder: "Ví dụ: ban-dem" }), "Lưu giá trị đang dùng, không gồm thay đổi chưa ghi.", { required: true });
      name.input.addEventListener("input", () => name.fail(""));
      const done = await openDialog({ title: "Sao lưu bộ giá trị", submitLabel: "Lưu", cancelLabel: "Bỏ qua", body: name.root, submit: async () => {
        const chosen = name.input.value.trim();
        if (!chosen) { name.fail("Chưa nhập tên bộ giá trị."); name.input.focus(); return false; }
        name.fail("");
        await api("presets", { action: "save", name: chosen });
      } });
      if (done) toast("Đã lưu bộ giá trị.");
    }],
    ["Khôi phục…", "presets", () => { location.hash = "#presets"; }],
    ["Tải mặc định", "undo", async () => {
      if (!draft.ready) return toast("Chưa đọc được thông số.", "error");
      if (!(await confirmAction("Tải mặc định", "Đưa mọi thông số khác mặc định về giá trị mặc định trong bản sửa. Chưa ghi vào cấu hình cho tới khi bạn bấm Xem và ghi.", "Tải mặc định", true, {
        details: ["Chỉ thay đổi bản sửa trong trình duyệt, chưa ghi vào cấu hình.", "Bạn vẫn xem lại và bấm Ghi để áp dụng.", "Có thể hoàn tác ngay sau đó."],
      }))) return;
      const before = new Map(draft.changes().map((change) => [change.key, change.after]));
      for (const spec of draft.schema.settings) if (!draft.isDefault(spec.key)) draft.set(spec.key, spec.default);
      toast("Đã đưa giá trị mặc định vào bản sửa. Xem lại rồi ghi.", "", {
        label: "Hoàn tác",
        run: () => {
          for (const spec of draft.schema.settings) {
            if (before.has(spec.key)) draft.set(spec.key, before.get(spec.key));
            else if (draft.isEdited(spec.key)) draft.revert(spec.key);
          }
          toast("Đã hoàn tác về bản sửa trước.");
        },
      });
    }],
  ];
  configList.replaceChildren(...configItems.map(([text, iconName, run]) => button(text, async () => {
    closeMenus();
    await run();
    if (!document.querySelector("dialog[open]") && (document.activeElement === document.body || !document.activeElement)) configTrigger.focus();
  }, { role: "menuitem" })));
  for (const [index, node] of [...configList.children].entries()) node.prepend(icon(configItems[index][1], 16));
  menu(configTrigger, configList);

  // Theme menu: the three looks, with a tick on the active one.
  const themeButtons = themes.map(([value, text]) => button(text, () => { setTheme(value); closeMenus(); paintTheme(); themeTrigger.focus(); }, { role: "menuitemradio" }));
  themeList.replaceChildren(...themeButtons);
  const paintTheme = () => {
    themeButtons.forEach((node, index) => node.setAttribute("aria-checked", String(themes[index][0] === currentTheme())));
    themeTrigger.replaceChildren(icon(themeIcons[currentTheme()] || "sun", 16));
    themeTrigger.setAttribute("aria-label", "Giao diện: " + (themes.find(([value]) => value === currentTheme())?.[1] || "Sáng"));
  };
  paintTheme();
  window.addEventListener("anydrip:theme", paintTheme);
  menu(themeTrigger, themeList);

  // Problems popover: what is wrong right now, with the way out.
  problemsButton.addEventListener("click", (event) => {
    event.stopPropagation();
    const open = problemsPop.hidden;
    closeMenus(problemsPop);
    problemsPop.hidden = !open;
    problemsButton.setAttribute("aria-expanded", String(open));
    if (open) (problemsPop.querySelector("a, button") || problemsPop).focus();
  });
  problemsPop.addEventListener("click", (event) => event.stopPropagation());
  problemsPop.addEventListener("keydown", (event) => {
    if (event.key !== "Escape") return;
    event.preventDefault();
    event.stopPropagation();
    problemsPop.hidden = true;
    problemsButton.setAttribute("aria-expanded", "false");
    problemsButton.focus();
  });
  problemsPop.addEventListener("focusout", (event) => {
    if (problemsPop.hidden) return;
    const next = event.relatedTarget;
    if (next && (problemsPop.contains(next) || next === problemsButton)) return;
    problemsPop.hidden = true;
    problemsButton.setAttribute("aria-expanded", "false");
  });

  // Layout switches: how many panes the workspace shows side by side.
  const layoutButtons = LAYOUTS.map(([value, title, svg]) => {
    const node = h("button", { type: "button", class: "layout-toggle", title, "aria-label": title, "aria-pressed": "false" },
      h("span", { "aria-hidden": "true" }));
    node.firstChild.innerHTML = '<svg viewBox="0 0 16 16">' + svg + "</svg>";
    node.addEventListener("click", () => onLayout?.(Number(value)));
    return node;
  });
  toggles.replaceChildren(...layoutButtons);

  document.addEventListener("click", () => closeMenus());
  document.addEventListener("keydown", (event) => { if (event.key === "Escape") closeMenus(); });

  let endpoints = "", lastProblems = "";
  function paintProblems(problems) {
    const list = problems || [];
    const signature = JSON.stringify(list.map((item) => [item.severity, item.area, item.message, item.action]));
    if (signature === lastProblems) return;
    lastProblems = signature;
    const count = problemsButton.querySelector(".badge-count");
    count.hidden = !list.length;
    count.textContent = String(list.length);
    problemsButton.classList.toggle("has-problems", list.length > 0);
    problemsButton.setAttribute("aria-label", list.length ? "Vấn đề đang mở, " + list.length + " vấn đề" : "Vấn đề đang mở");
    if (!list.length) {
      problemsPop.replaceChildren(
        h("header", null, h("span", null, "Vấn đề đang mở"), h("a", { href: "#events", onclick: () => closeMenus() }, "Xem sự kiện")),
        h("div", { class: "pop-empty" }, "Không có vấn đề nào. Mọi chặng đang ổn."));
      return;
    }
    const items = list.map((problem) => {
      const href = areaPage[problem.area] || "#events";
      const tone = problem.severity === "error" ? "tone-error" : "tone-warn";
      return h("a", { class: "pop-item", href, onclick: () => closeMenus() },
        icon(problem.severity === "error" ? "alertCircle" : "alert", 16, tone),
        h("span", null, h("b", null, problem.message), problem.action ? h("small", null, problem.action) : null));
    });
    problemsPop.replaceChildren(
      h("header", null, h("span", null, "Vấn đề đang mở"), h("a", { href: "#events?level=error", onclick: () => closeMenus() }, "Xem sự kiện")),
      h("div", { class: "pop-list" }, items));
  }

  function update(store) {
    const snapshot = store.snapshot;
    const state = routerState(snapshot?.router);
    const lost = store.connected === false;
    led.className = "led " + (lost ? "error" : state?.tone || "");
    live.classList.toggle("lost", lost);
    setText(liveText, lost ? "Mất kết nối" : store.connected === null ? "Đang kết nối" : state?.tone === "error" ? "9Router lỗi" : state?.tone === "warn" ? "Cần đăng nhập" : "Trực tiếp");
    live.title = lost ? "Không kết nối được với AnyDrip" : state ? "9Router: " + state.text : "Đang kết nối tới AnyDrip";
    if (snapshot) {
      const routerHost = (() => { try { return new URL(snapshot.router?.url || "http://127.0.0.1:20128").host; } catch { return "127.0.0.1:20128"; } })();
      const gatewayHost = (() => { try { return new URL(snapshot.input?.baseUrl || location.origin).host; } catch { return location.host; } })();
      const next = routerHost + "|" + gatewayHost;
      if (next !== endpoints) {
        endpoints = next;
        conn.replaceChildren(h("option", { value: "router" }, "9Router · " + routerHost), h("option", { value: "gateway" }, "AnyDrip · " + gatewayHost));
      }
      paintProblems(snapshot.problems);
    }
    conn.value = parseHash().page === "system" ? "gateway" : "router";
    paused = !!snapshot?.input?.paused;
    setAction(pause, paused ? "play" : "pause", paused ? "Nhận lại yêu cầu" : "Tạm dừng nhận");
    pause.disabled = lost;
    setAction(quick, stopped ? "play" : "zap", stopped ? "Chạy tiếp" : "Dừng nhanh");
    quick.disabled = lost;
    save.disabled = lost;
    const pending = draft.changes().length;
    saveCount.hidden = !pending;
    setText(saveCount, String(pending));
    save.classList.toggle("dirty", pending > 0);
    save.setAttribute("aria-label", pending ? "Ghi cấu hình, " + pending + " thay đổi chưa ghi" : "Ghi cấu hình");
    const count = String(layout?.() ?? 1);
    layoutButtons.forEach((node, index) => node.setAttribute("aria-pressed", String(LAYOUTS[index][0] === count)));
  }
  update.quickStop = () => quick.click();
  return update;
}
