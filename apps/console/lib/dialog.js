import { $, h, button } from "./dom.js";

let toastTimer;
export function toast(text, tone = "") {
  const node = $("#toast");
  node.textContent = text;
  node.className = tone ? "tone-" + tone : "";
  node.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => (node.hidden = true), tone === "error" ? 9000 : 4000);
}

// Runs one user action: locks its button, reports a failure, returns true on success.
export async function attempt(control, work, done) {
  if (control) control.disabled = true;
  try {
    await work();
    if (done) toast(done);
    return true;
  } catch (error) {
    toast(error.message, "error");
    return false;
  } finally {
    if (control) control.disabled = false;
  }
}

// submit(close) runs on the main button; a thrown error stays visible inside the dialog.
export function openDialog({ title, body, submitLabel, submit, cancelLabel = "Đóng", wide = false, danger = false }) {
  return new Promise((resolve) => {
    const problem = h("p", { class: "form-error", role: "alert", hidden: true });
    const main = submitLabel && h("button", { type: "submit", class: danger ? "danger" : "primary" }, submitLabel);
    const form = h("form", { method: "dialog", novalidate: true },
      h("div", { class: "dialog-head" }, h("h2", null, title), button("✕", () => dialog.close(), { class: "dialog-close", "aria-label": "Đóng hộp thoại", title: "Đóng" })),
      h("div", { class: "dialog-body" }, body), problem,
      h("div", { class: "dialog-actions" }, button(cancelLabel, () => dialog.close()), main));
    const dialog = h("dialog", { class: wide ? "wide" : null, "aria-label": title }, form);
    let result = false;
    form.addEventListener("submit", async (event) => {
      event.preventDefault();
      if (!main || main.disabled) return;
      main.disabled = true;
      problem.hidden = true;
      try {
        const answer = await submit?.();
        if (answer === false) return;
        result = answer ?? true;
        dialog.close();
      } catch (error) {
        problem.textContent = error.message;
        problem.hidden = false;
      } finally {
        main.disabled = false;
      }
    });
    dialog.addEventListener("close", () => { dialog.remove(); resolve(result); });
    document.body.append(dialog);
    dialog.showModal();
    if (danger) form.querySelector(".dialog-actions button")?.focus();
  });
}

export const confirmAction = (title, text, submitLabel, danger = true) =>
  openDialog({ title, body: h("p", null, text), submitLabel, cancelLabel: "Không", danger });

export function download(name, text) {
  const url = URL.createObjectURL(new Blob([text], { type: "application/json" }));
  h("a", { href: url, download: name }).click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}
