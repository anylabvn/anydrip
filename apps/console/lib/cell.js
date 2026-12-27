import { h } from "./dom.js";
import { NONE, fullTime, until } from "./format.js";

// When the fleet or member tries again: a countdown when scheduled, "cần bạn xử lý" when nothing is scheduled.
export const retryCell = (at) => (at
  ? { text: until(at), title: fullTime(at) }
  : at === null ? { text: "Cần bạn xử lý", tone: "warn", title: "AnyDrip không tự thử lại, cần bạn xử lý." }
    : { text: "\u00a0", title: "" });

// A cell is null (no data), a string or number, or {text, tone, title, href, mono}.
// tone: ok | warn | error | info | muted
export function patchCell(target, cell) {
  const spec = cell == null || typeof cell !== "object" ? { text: cell } : cell;
  const empty = spec.text == null || spec.text === "";
  const text = empty ? NONE : String(spec.text);
  const title = spec.title ?? (empty ? "Chưa có số liệu" : text);
  const signature = [text, spec.tone, title, spec.href, spec.mono, spec.badge].join("\u0001");
  if (target.cellSignature === signature) return;
  target.cellSignature = signature;
  const tag = spec.href ? "A" : "SPAN";
  let inner = target.firstElementChild;
  if (inner?.tagName !== tag) {
    inner = h(tag);
    target.replaceChildren(inner);
  }
  inner.textContent = text;
  inner.className = [empty ? "nil" : "", spec.tone ? "tone-" + spec.tone : "", spec.badge ? "badge" : "", spec.mono ? "mono" : ""]
    .filter(Boolean).join(" ");
  if (spec.href) inner.setAttribute("href", spec.href);
  target.title = title;
}
