import { $, h, button } from "./dom.js";
import { icon } from "./icons.js";

const reducedMotion = matchMedia("(prefers-reduced-motion: reduce)");
export const prefersReducedMotion = () => reducedMotion.matches;

// Dialogs that are playing their exit animation, mapped to a function that finishes closing them at once.
const closing = new Map();
// Called before a new dialog is built so only one <dialog> is ever in the page.
export function finishClosingDialogs() {
  for (const finish of [...closing.values()]) finish();
}
// Closes the dialog at once (so the page is interactive again), then keeps the panel and a scrim
// on screen for the shorter exit animation before removing them. Reduced motion removes at once.
export function closeWithMotion(dialog, finish) {
  if (closing.has(dialog)) return;
  if (prefersReducedMotion()) { finish(); dialog.remove(); return; }
  const scrim = h("div", { class: "dialog-scrim", "aria-hidden": "true" });
  document.body.append(scrim);
  dialog.classList.add("closing");
  let done = false, timer = 0;
  const cleanup = () => {
    if (done) return;
    done = true;
    dialog.removeEventListener("animationend", onEnd);
    clearTimeout(timer);
    closing.delete(dialog);
    dialog.remove();
    scrim.remove();
  };
  const onEnd = (event) => { if (event.target === dialog) cleanup(); };
  closing.set(dialog, cleanup);
  dialog.addEventListener("animationend", onEnd);
  timer = setTimeout(cleanup, 260);
  finish();
}

let toastTimer, toastHideTimer;
function hideToast(node, immediate = false) {
  clearTimeout(toastTimer);
  clearTimeout(toastHideTimer);
  if (immediate || prefersReducedMotion()) {
    node.hidden = true;
    node.classList.remove("leaving");
    return;
  }
  node.classList.add("leaving");
  toastHideTimer = setTimeout(() => {
    node.hidden = true;
    node.classList.remove("leaving");
  }, 170);
}
function armToast(node, ms) {
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => hideToast(node), ms);
}
// Screen readers hear toasts through two always-present live regions, so a toast that replaces
// another one is still announced. Errors use the assertive region.
function announce(text, assertive) {
  const node = $("#" + (assertive ? "alert-announcer" : "announcer"));
  if (!node) return;
  node.textContent = "";
  setTimeout(() => { node.textContent = text; }, 25);
}
// tone: "" | "error" | "warn"; action: { label, run } adds an undo/retry button that keeps the toast open longer.
export function toast(text, tone = "", action = null) {
  const node = $("#toast");
  if (!node.dataset.wired) {
    node.dataset.wired = "1";
    const pause = () => clearTimeout(toastTimer);
    const resume = () => { if (!node.hidden && !document.hidden && !node.contains(document.activeElement)) armToast(node, 3000); };
    node.addEventListener("mouseenter", pause);
    node.addEventListener("mouseleave", resume);
    node.addEventListener("focusin", pause);
    node.addEventListener("focusout", resume);
    // A toast should still be readable when the operator comes back to the tab.
    document.addEventListener("visibilitychange", () => { if (document.hidden) pause(); else resume(); });
    node.addEventListener("keydown", (event) => {
      if (event.key !== "Escape") return;
      hideToast(node);
    });
  }
  clearTimeout(toastHideTimer);
  node.classList.remove("leaving");
  const parts = [icon(tone === "error" ? "alertCircle" : tone === "warn" ? "alert" : "checkCircle", 16), h("span", { class: "toast-text" }, text)];
  if (action) {
    parts.push(button(action.label, async () => {
      hideToast(node);
      try {
        await action.run();
      } catch (error) {
        toast(error.message, "error");
      }
    }, { class: "toast-action" }));
  }
  node.replaceChildren(...parts);
  node.className = tone ? "tone-" + tone : "";
  node.hidden = false;
  announce(text, tone === "error");
  armToast(node, action ? 8000 : tone === "error" ? 9000 : 4000);
}

// Runs one user action: locks its button, reports a failure, returns true on success.
export async function attempt(control, work, done, action = null) {
  if (control) { control.disabled = true; control.setAttribute("aria-busy", "true"); }
  try {
    await work();
    if (done) toast(done, "", action);
    return true;
  } catch (error) {
    toast(error.message, "error");
    return false;
  } finally {
    if (control) { control.disabled = false; control.removeAttribute("aria-busy"); }
  }
}

const FOCUSABLE = 'a[href], button:not([disabled]), input:not([disabled]):not([type="hidden"]), select:not([disabled]), textarea:not([disabled]), [tabindex]:not([tabindex="-1"])';
export function focusables(root) {
  return [...root.querySelectorAll(FOCUSABLE)].filter((node) => !node.closest("[hidden], [inert]") && node.getClientRects().length > 0);
}

// Keeps Tab inside a container and routes Escape to onEscape. Returns a release function.
export function trapFocus(root, { onEscape } = {}) {
  const onKey = (event) => {
    if (event.key === "Escape" && onEscape) {
      event.preventDefault();
      event.stopPropagation();
      onEscape();
      return;
    }
    if (event.key !== "Tab") return;
    const items = focusables(root);
    if (!items.length) { event.preventDefault(); return; }
    const first = items[0], last = items.at(-1), index = items.indexOf(document.activeElement);
    if (index === -1) { event.preventDefault(); (event.shiftKey ? last : first).focus(); }
    else if (event.shiftKey && index === 0) { event.preventDefault(); last.focus(); }
    else if (!event.shiftKey && index === items.length - 1) { event.preventDefault(); first.focus(); }
  };
  root.addEventListener("keydown", onKey);
  return () => root.removeEventListener("keydown", onKey);
}

let dialogSerial = 0;
// submit(close) runs on the main button; a thrown error stays visible inside the dialog.
export function openDialog({ title, body, submitLabel, submit, cancelLabel = "Đóng", wide = false, danger = false }) {
  finishClosingDialogs();
  return new Promise((resolve) => {
    const id = "dialog-" + ++dialogSerial;
    const previous = document.activeElement instanceof HTMLElement ? document.activeElement : null;
    const problemText = h("span");
    const problem = h("div", { class: "form-error", role: "alert", hidden: true }, icon("alertCircle", 16), problemText);
    const main = submitLabel && h("button", { type: "submit", class: danger ? "danger" : "primary" }, submitLabel);
    const heading = h("h2", { id: id + "-title" }, danger ? h("span", { class: "dialog-danger", "aria-hidden": "true" }, icon("alert", 16)) : null, title);
    const bodyNode = h("div", { class: "dialog-body" }, body);
    let result = false, release = null, finished = false;
    const finalize = () => {
      if (finished) return;
      finished = true;
      release?.();
      release = null;
      if (document.activeElement === document.body || !document.activeElement) {
        if (previous?.isConnected) previous.focus({ preventScroll: true });
        else $("#main")?.focus({ preventScroll: true });
      }
      resolve(result);
    };
    const finish = () => { if (dialog.open) dialog.close(); finalize(); };
    const requestClose = () => closeWithMotion(dialog, finish);
    const form = h("form", { method: "dialog", novalidate: true },
      h("div", { class: "dialog-head" }, heading,
        button(icon("x", 16), () => { if (!main?.disabled) requestClose(); }, { class: "dialog-close", "aria-label": "Đóng hộp thoại", title: "Đóng" })),
      bodyNode, problem,
      h("div", { class: "dialog-actions" }, button(cancelLabel, () => { if (!main?.disabled) requestClose(); }), main));
    const dialog = h("dialog", { class: wide ? "wide" : null, "aria-labelledby": heading.id }, form);
    const description = bodyNode.querySelector(".confirm-text");
    if (description) {
      description.id = description.id || id + "-desc";
      dialog.setAttribute("aria-describedby", description.id);
    }
    form.addEventListener("submit", async (event) => {
      event.preventDefault();
      if (!main || main.disabled) return;
      main.disabled = true;
      main.setAttribute("aria-busy", "true");
      problem.hidden = true;
      try {
        const answer = await submit?.();
        if (answer === false) return;
        result = answer ?? true;
        requestClose();
      } catch (error) {
        problemText.textContent = error.message;
        problem.hidden = false;
      } finally {
        main.disabled = false;
        main.removeAttribute("aria-busy");
      }
    });
    dialog.addEventListener("cancel", (event) => {
      event.preventDefault();
      if (!main?.disabled) requestClose();
    });
    dialog.addEventListener("close", () => { if (!dialog.classList.contains("closing")) { finalize(); dialog.remove(); } });
    dialog.addEventListener("click", (event) => { if (event.target === dialog && !main?.disabled) requestClose(); });
    document.body.append(dialog);
    dialog.showModal();
    release = trapFocus(dialog, { onEscape: () => { if (!main?.disabled) requestClose(); } });
    if (danger) form.querySelector(".dialog-actions button")?.focus();
    else (form.querySelector(".dialog-body input:not([type=hidden]):not([type=checkbox]):not([type=radio]), .dialog-body textarea, .dialog-body select") || main || form.querySelector(".dialog-actions button"))?.focus();
  });
}

// A confirmation that spells out what will happen. details: extra consequences; irreversible adds a warning line.
export const confirmAction = (title, text, submitLabel, danger = true, { details = [], irreversible = false } = {}) =>
  openDialog({
    title, submitLabel, cancelLabel: "Không", danger,
    body: [
      h("p", { class: "confirm-text" }, text),
      details.length ? h("ul", { class: "confirm-details" }, details.map((item) => h("li", null, item))) : null,
      irreversible ? h("p", { class: "confirm-warning" }, icon("alert", 14), "Không thể hoàn tác thao tác này.") : null,
    ],
  });

export function download(name, text) {
  const url = URL.createObjectURL(new Blob([text], { type: "application/json" }));
  h("a", { href: url, download: name }).click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}
