import { h } from "./dom.js";
import { icon } from "./icons.js";
import { NONE, fullTime, until } from "./format.js";

// When the fleet or member tries again: a countdown when scheduled, "cần bạn xử lý" when nothing is scheduled.
export const retryCell = (at) => (at
  ? { text: until(at), title: fullTime(at) }
  : at === null ? { text: "Cần bạn xử lý", tone: "warn", title: "AnyDrip không tự thử lại, cần bạn xử lý." }
    : { text: "\u00a0", title: "" });

// Copies text and briefly swaps the icon to a tick. Falls back to a hidden textarea when the clipboard API is blocked.
export async function copyText(text) {
  try {
    await navigator.clipboard.writeText(text);
    return true;
  } catch {
    const area = h("textarea", { value: text, readonly: true, "aria-hidden": "true" });
    area.style.position = "fixed";
    area.style.opacity = "0";
    document.body.append(area);
    area.select();
    let done = false;
    try { done = document.execCommand("copy"); } catch { done = false; }
    area.remove();
    return done;
  }
}

// A small copy control that appears on row hover or focus; it never takes a tab stop of its own.
function copyButton(label = "Chép") {
  const node = h("button", { type: "button", class: "copy-button", title: label, "aria-label": label, tabindex: "-1" }, icon("copy", 12));
  node.addEventListener("click", async (event) => {
    event.stopPropagation();
    const text = node.dataset.copy || "";
    if (!text) return;
    await copyText(text);
    node.classList.add("copied");
    node.replaceChildren(icon("check", 12));
    clearTimeout(node.timer);
    node.timer = setTimeout(() => {
      node.classList.remove("copied");
      node.replaceChildren(icon("copy", 12));
    }, 1400);
  });
  return node;
}

// A cell is null (no data), a string or number, or {text, tone, title, href, mono, copy, copyLabel}.
// tone: ok | warn | error | info | muted
export function patchCell(target, cell) {
  const spec = cell == null || typeof cell !== "object" ? { text: cell } : cell;
  const empty = spec.text == null || spec.text === "";
  const text = empty ? NONE : String(spec.text);
  const title = spec.title ?? (empty ? "Chưa có số liệu" : text);
  const signature = [text, spec.tone, title, spec.href, spec.mono, spec.badge, spec.copy, spec.copyLabel].join("\u0001");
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
  let copy = target.querySelector(":scope > .copy-button");
  if (spec.copy) {
    if (!copy) { copy = copyButton(spec.copyLabel); target.append(copy); }
    copy.dataset.copy = spec.copy;
    copy.title = spec.copyLabel || "Chép";
    copy.setAttribute("aria-label", copy.title);
  } else if (copy) copy.remove();
  target.title = title;
}
