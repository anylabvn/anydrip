import { h, button } from "../lib/dom.js";
import { patchCell } from "../lib/cell.js";
import { clock, num, rate, span } from "../lib/format.js";
import { currentTheme, setTheme, themes } from "../lib/theme.js";

const items = [
  ["AnyDrip", "#system", ({ connected, readAt }) => connected
    ? { text: "Đã kết nối", tone: "ok", title: "Số liệu lúc " + clock(readAt) }
    : { text: connected === null ? "Đang kết nối" : "Mất kết nối", tone: connected === null ? "muted" : "error" }],
  ["9Router", "#router", ({ snapshot }) => routerState(snapshot?.router)],
  ["Proxy dùng được", "#supply", ({ snapshot }) => {
    const supply = snapshot?.supply;
    if (!supply) return null;
    return { text: num(supply.usable) + " / cần " + num(supply.demand), tone: supply.deficit > 0 ? "warn" : null };
  }],
  ["Nhóm đủ", "#fleets", ({ snapshot }) => {
    const fleets = snapshot?.fleets?.filter((fleet) => fleet.phase !== "paused");
    if (!fleets) return null;
    const ready = fleets.filter((fleet) => fleet.phase === "ready").length;
    const blocked = fleets.some((fleet) => fleet.phase === "blocked");
    return { text: ready + " / " + fleets.length, tone: blocked ? "error" : ready < fleets.length ? "warn" : null };
  }],
  ["Vào", "#input", ({ snapshot }) => perSecond(snapshot, "inRps")],
  ["Ra", "#output", ({ snapshot }) => perSecond(snapshot, "outRps")],
  ["Lỗi", "#events?level=error", ({ snapshot }) => {
    const points = snapshot?.series?.points;
    if (!points?.length) return null;
    const count = points.reduce((sum, point) => sum + (point.errors || 0), 0);
    const covered = span(points.length * snapshot.series.stepSec * 1000);
    return { text: num(count), tone: count ? "error" : null, title: count + " yêu cầu lỗi trong " + covered + " gần nhất" };
  }],
];
function perSecond(snapshot, key) {
  const value = rate(snapshot?.series?.points?.at(-1)?.[key]);
  return value == null ? null : value + "/giây";
}
export function routerState(router) {
  if (!router) return null;
  if (!router.reachable) return { text: "Không kết nối được", tone: "error" };
  if (!router.authenticated) return { text: "Chưa đăng nhập", tone: "warn" };
  return { text: "Sẵn sàng", tone: "ok" };
}

export function createStatusBar(root) {
  const cells = items.map(([name, href, get]) => {
    const value = h("b");
    return { get, value, node: h("a", { href }, h("span", null, name), value) };
  });
  const pending = h("a", { href: "#config?view=changed", class: "pending", hidden: true });
  const theme = button("", () => {
    const order = themes.map(([value]) => value);
    setTheme(order[(order.indexOf(currentTheme()) + 1) % order.length]);
    showTheme();
  }, { title: "Đổi màu giao diện" });
  const showTheme = () => (theme.textContent = "Màu: " + themes.find(([value]) => value === currentTheme())[1].toLowerCase());
  showTheme();
  root.append(...cells.map((cell) => cell.node), h("span", { class: "spacer" }), pending, theme);
  return function update(store, changes) {
    root.classList.toggle("lost", store.connected === false);
    for (const cell of cells) patchCell(cell.value, cell.get(store));
    pending.hidden = !changes;
    pending.textContent = changes + " thông số chưa ghi";
  };
}
