import { h, button, setText } from "../lib/dom.js";
import { icon } from "../lib/icons.js";
import { createFacts } from "../lib/facts.js";
import { pane, link } from "../lib/pane.js";
import { ago, fullTime, num, span } from "../lib/format.js";
import { api } from "../lib/api.js";
import { every } from "../lib/poll.js";
import { attempt, confirmAction, openDialog } from "../lib/dialog.js";
import { currentTheme, setTheme, themes } from "../lib/theme.js";
import { field } from "../lib/form.js";
import { createStage } from "../lib/stage.js";
import { createPill } from "../lib/cards.js";
import { routerState } from "../shell/statusbar.js";
import { settingsPane } from "./shared.js";

const READ_MS = 3000;
// Starting, updating or restarting waits for running requests and may download a release.
const LONG_MS = 180000;

// Without its own process manager AnyDrip can neither update 9Router nor restart anything.
const outside = (item) => item.managed === false && { text: "Không quản lý", tone: "muted" };

export function mount({ route, setTitle }) {
  let status = null, snapshot = null;
  const app = createFacts([
    ["Khởi động lúc", ({ startedAt }) => fullTime(startedAt)], ["Đã chạy", ({ uptimeMs }) => span(uptimeMs)],
    ["CPU", ({ process }) => (process?.cpu == null ? null : num(process.cpu, 1) + " %")], ["Bộ nhớ", ({ process }) => (process?.ramMiB == null ? null : num(process.ramMiB) + " MiB")],
  ], "AnyDrip");
  const router = createFacts([
    ["Tiến trình", (item) => (item.managed === false ? { text: "Chạy bên ngoài AnyDrip", tone: "muted" } : item.running ? { text: "Đang chạy", tone: "ok" } : { text: "Đã dừng", tone: "error" })],
    ["Đăng nhập quản trị", () => (snapshot?.router?.authenticated == null ? null : snapshot.router.authenticated ? { text: "Đã đăng nhập", tone: "ok" } : { text: "Chưa đăng nhập", tone: "warn" })],
    ["Phiên bản", (item) => item.version || snapshot?.router?.version], ["Bản mới nhất", (item) => outside(item) || item.latest || { text: "Chưa kiểm tra", tone: "muted" }], ["Bản trước", (item) => outside(item) || item.previous || { text: "Không có", tone: "muted" }],
    ["Tìm bản mới", (item) => outside(item) || (item.checked ? { text: ago(new Date(item.checked).getTime()), title: String(item.checked) } : { text: "Chưa lần nào", tone: "muted" })],
  ], "9Router");
  const appPill = createPill("AnyDrip"), routerPill = createPill("9Router"), loginPill = createPill("Đăng nhập quản trị");
  const faultText = h("span");
  const fault = h("div", { class: "reason tone-error fault-inline", role: "alert", hidden: true },
    icon("alertCircle", 16), faultText, button("Thử lại", () => read()), link("Sự kiện hệ thống", "#events?area=system"));
  const setupNote = h("p", { class: "notice tone-warn", hidden: true }, "9Router chưa được đặt mật khẩu quản trị. Đặt mật khẩu để AnyDrip quản lý tiến trình, cập nhật và khởi động lại 9Router.");
  // What the supervisor answered is the new state, so the page shows it before the next poll.
  const apply = (next) => { if (next && next.managed !== undefined) { status = next; paint(); } };
  const run = (text, action, done, question, danger = true) => button(text, async (event) => {
    const control = event.currentTarget;
    if (question && !(await confirmAction(text, question, text, danger))) return;
    let answer = null;
    const worked = await attempt(control, async () => { answer = await api("runtime", { action }, LONG_MS); }, done);
    if (worked) { apply(answer); read(); }
  });
  const wait = "Yêu cầu đang chạy được chờ xong trước. Trong lúc đó yêu cầu mới phải đợi.";
  const start = run("Chạy", "start", "9Router đang chạy."), stop = run("Dừng", "stop", "Đã dừng 9Router.", "Mọi yêu cầu sẽ lỗi cho tới khi chạy lại.");
  const restart = run("Khởi động lại 9Router", "restart", "Đã khởi động lại 9Router.", wait, false), check = run("Tìm bản mới", "check", "Đã kiểm tra bản mới.");
  const update = run("Cập nhật", "update", "Đã cập nhật 9Router.", "Dữ liệu 9Router được sao lưu trước. " + wait, false);
  const rollback = run("Về bản trước", "rollback", "Đã về bản trước.", "Dữ liệu 9Router cũng trở về lúc trước khi cập nhật. Thay đổi sau đó sẽ mất.");
  const restartApp = run("Khởi động lại AnyDrip", "restartGateway", "Đang khởi động lại AnyDrip.", wait, false);
  const login = button("Đăng nhập", async () => {
    const first = !!status?.setup;
    const password = field(first ? "Mật khẩu mới" : "Mật khẩu 9Router", h("input", { type: "password", autocomplete: first ? "new-password" : "current-password" }), first ? "Từ 8 ký tự. AnyDrip dùng mật khẩu này để quản lý 9Router." : "Mật khẩu trang quản trị của 9Router.");
    await openDialog({ title: first ? "Đặt mật khẩu 9Router" : "Đăng nhập 9Router", submitLabel: first ? "Đặt mật khẩu" : "Đăng nhập", cancelLabel: "Bỏ qua", body: password.root, submit: async () => {
      if (password.input.value.length < 8) throw Error("Mật khẩu có ít nhất 8 ký tự.");
      await api("runtime", { action: "connect", password: password.input.value });
    } });
    read();
  });
  const dashboard = h("a", { class: "button", target: "_blank", rel: "noreferrer", hidden: true }, "Mở trang 9Router");
  const theme = h("select", { "aria-label": "Màu giao diện", onchange: () => setTheme(theme.value) }, themes.map(([value, text]) => h("option", { value }, text)));
  theme.value = currentTheme();
  const syncTheme = () => { theme.value = currentTheme(); };
  window.addEventListener("anydrip:theme", syncTheme);
  const settings = settingsPane("system");

  function paint() {
    if (!status) return;
    router.update(status);
    routerPill.set(status.managed === false ? { text: "Chạy bên ngoài", tone: "" } : status.running ? { text: "Đang chạy", tone: "ok" } : { text: "Đã dừng", tone: "error" });
    fault.hidden = !status.fault;
    setText(faultText, status.fault || "");
    setupNote.hidden = !status.setup;
    const managed = status.managed !== false;
    start.hidden = !managed || status.running;
    stop.hidden = restart.hidden = !managed || !status.running;
    check.hidden = login.hidden = restartApp.hidden = !managed;
    update.hidden = !status.hasUpdate;
    rollback.hidden = !managed || !status.previous;
    login.textContent = status.setup ? "Đặt mật khẩu 9Router" : "Đăng nhập";
    for (const control of [start, stop, restart, check, update, rollback]) control.disabled = !!status.busy;
  }
  async function read() {
    try { status = await api("runtime", { action: "status" }); }
    catch (error) { if (!error.offline) { setText(faultText, "Không đọc được trạng thái 9Router: " + error.message); fault.hidden = false; } return; }
    paint();
  }
  const end = every(READ_MS, read);
  let view;
  const stage = createStage({
    page: "system", title: "Ứng dụng và 9Router", area: "system",
    onTitle: (title) => { view.title = title; setTitle(title); },
    monitor: h("div", { class: "hop-page" },
      h("p", { class: "page-note" }, "AnyDrip chạy relay và giữ 9Router; trang này cho biết tiến trình, phiên bản và cách đăng nhập."),
      h("div", { class: "pills" }, appPill.node, routerPill.node, loginPill.node),
      fault,
      h("div", { class: "columns three grow" },
        pane("AnyDrip", {}, app.root, h("div", { class: "pane-actions" }, restartApp, h("label", { class: "inline" }, "Màu giao diện", theme))),
        pane("9Router", {}, setupNote, router.root, h("div", { class: "pane-actions" }, login, start, stop, restart, check, update, rollback, dashboard)), settings.root)),
  });
  view = {
    title: "Ứng dụng và 9Router",
    links: [link("9Router", "#router"), link("Sự kiện hệ thống", "#events?area=system")],
    root: stage.root,
    route(next) {
      stage.show(next.args[0] === "config" ? "config" : "monitor", next);
      view.title = stage.title();
      return true;
    },
    update(store) {
      snapshot = store.snapshot;
      appPill.set(store.connected === false ? { text: "Mất kết nối", tone: "error" } : store.connected === null ? { text: "Đang kết nối", tone: "" } : { text: "Đã kết nối", tone: "ok" });
      const auth = snapshot?.router?.authenticated;
      loginPill.set(auth == null ? { text: "", tone: "" } : auth ? { text: "Đã đăng nhập", tone: "ok" } : { text: "Chưa đăng nhập", tone: "warn" });
      if (!status) routerPill.set(routerState(snapshot?.router));
      if (snapshot) {
        app.update(snapshot);
        const url = snapshot.router?.url || "";
        dashboard.hidden = !/^https?:\/\//.test(url);
        if (!dashboard.hidden) dashboard.href = url;
      }
      if (status) router.update(status);
    },
    destroy() { end(); window.removeEventListener("anydrip:theme", syncTheme); settings.destroy(); stage.destroy(); },
  };
  view.route(route);
  return view;
}
