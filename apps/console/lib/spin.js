import { h } from "./dom.js";

// Wraps a numeric input with the up/down arrows of the drive tool; Shift steps ten times.
export function withSpin(input, { min = -Infinity, max = Infinity, step = 1 } = {}) {
  const bump = (direction, big) => {
    const current = Number(input.value);
    const base = Number.isFinite(current) ? current : Number.isFinite(min) ? min : 0;
    const next = Math.min(max, Math.max(min, base + direction * step * (big ? 10 : 1)));
    input.value = String(Number(next.toFixed(6)));
    input.dispatchEvent(new Event("input", { bubbles: true }));
  };
  const up = h("button", { type: "button", tabindex: "-1", "aria-label": "Tăng", title: "Tăng (giữ Shift để tăng nhanh)" }, "▲");
  const down = h("button", { type: "button", tabindex: "-1", "aria-label": "Giảm", title: "Giảm (giữ Shift để giảm nhanh)" }, "▼");
  up.addEventListener("click", (event) => bump(1, event.shiftKey));
  down.addEventListener("click", (event) => bump(-1, event.shiftKey));
  // Arrow keys step the value from the keyboard, matching the spin buttons (Shift steps ten times).
  input.addEventListener("keydown", (event) => {
    if (event.key !== "ArrowUp" && event.key !== "ArrowDown") return;
    event.preventDefault();
    bump(event.key === "ArrowUp" ? 1 : -1, event.shiftKey);
  });
  return h("span", { class: "spin" + (input.classList.contains("short") ? " short" : "") }, input, h("span", { class: "spin-buttons" }, up, down));
}
