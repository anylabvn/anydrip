import { h } from "../lib/dom.js";
import { patchCell } from "../lib/cell.js";
import { clock, num, rate, span } from "../lib/format.js";

function led(tone) {
  return h("i", { class: "led " + (tone || ""), "aria-hidden": "true" });
}

const cells = [
  ["", "#system", ({ connected, readAt }) => connected
    ? { text: "Đã kết nối", tone: "ok", title: "Số liệu lúc " + clock(readAt) }
    : { text: connected === null ? "Đang kết nối" : "Mất kết nối", tone: connected === null ? "muted" : "error" }],
  ["Proxy", "#supply", ({ snapshot }) => {
    const supply = snapshot?.supply;
    if (!supply) return null;
    return { text: num(supply.usable) + " / cần " + num(supply.demand), tone: supply.deficit > 0 ? "warn" : "ok" };
  }],
  ["Nhóm đủ", "#fleets", ({ snapshot }) => {
    const fleets = snapshot?.fleets?.filter((fleet) => fleet.phase !== "paused");
    if (!fleets) return null;
    const ready = fleets.filter((fleet) => fleet.phase === "ready").length;
    const blocked = fleets.some((fleet) => fleet.phase === "blocked");
    return { text: ready + " / " + fleets.length, tone: blocked ? "error" : ready < fleets.length ? "warn" : "ok" };
  }],
  ["Pool", "#optimize", ({ snapshot }) => {
    const fleets = snapshot?.fleets;
    if (!fleets) return null;
    const ready = fleets.reduce((sum, fleet) => sum + (fleet.ready || 0), 0);
    const desired = fleets.reduce((sum, fleet) => sum + (fleet.desired || 0), 0);
    return { text: ready + " / " + desired, tone: ready < desired ? "warn" : "ok", title: "Cỡ pool: " + ready + " / " + desired + " provider sẵn sàng" };
  }],
];
const boxes = [
  ["Vào", ({ snapshot }) => perSecond(snapshot, "inRps")],
  ["Ra", ({ snapshot }) => perSecond(snapshot, "outRps")],
  ["Lỗi", ({ snapshot }) => {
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
  const cellsBuilt = cells.map(([name, href, get]) => {
    const value = h("b");
    const light = led();
    return { get, value, light, node: h("a", { href }, light, name ? h("span", null, name) : null, value) };
  });
  const boxesBuilt = boxes.map(([name, get]) => {
    const value = h("b");
    return { get, value, node: h("span", { class: "box" }, h("span", null, name), value) };
  });
  const pending = h("a", { href: "#config?view=changed", class: "pending", hidden: true });
  root.replaceChildren(...cellsBuilt.map((cell) => cell.node), pending, h("span", { class: "spacer" }), ...boxesBuilt.map((box) => box.node));

  return function update(store, changes) {
    root.classList.toggle("lost", store.connected === false);
    for (const cell of cellsBuilt) {
      const spec = cell.get(store);
      patchCell(cell.value, spec);
      cell.light.className = "led " + (spec?.tone || "");
    }
    for (const box of boxesBuilt) patchCell(box.value, box.get(store));
    pending.hidden = !changes;
    pending.textContent = changes + " thông số chưa ghi";
  };
}
