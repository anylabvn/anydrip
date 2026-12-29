import { h, button } from "./dom.js";

let serial = 0;
// Labelled control with a hint, its own error line, a dirty marker and an optional per-field reset.
export function field(name, input, hint, { required = false, onReset = null, resetLabel = "Đặt lại" } = {}) {
  const id = "field-" + ++serial;
  const note = hint && h("small", { id: id + "-hint" }, hint);
  const problem = h("div", { class: "field-error", id: id + "-error", hidden: true });
  const dirty = h("span", { class: "field-dirty", hidden: true }, "Đã sửa");
  const reset = onReset && button(resetLabel, () => onReset(), { type: "button", class: "link-button field-reset", hidden: true, title: "Trả mục này về giá trị ban đầu" });
  const label = h("label", { for: id }, name);
  const head = h("div", { class: "field-label" }, label,
    required ? h("span", { class: "field-req" }, "Bắt buộc") : null,
    onReset ? h("span", { class: "field-marks" }, dirty, reset) : dirty);
  input.id = id;
  if (required) input.setAttribute("aria-required", "true");
  input.setAttribute("aria-describedby", [note && note.id, problem.id].filter(Boolean).join(" "));
  const root = h("div", { class: "field" + (required ? " required" : "") }, head, h("div", { class: "field-input" }, input, note, problem));
  return {
    root, input,
    fail(text) {
      problem.textContent = text || "";
      problem.hidden = !text;
      input.toggleAttribute("aria-invalid", !!text);
      if (text) input.setAttribute("aria-errormessage", problem.id);
      else input.removeAttribute("aria-errormessage");
      root.classList.toggle("invalid", !!text);
    },
    setDirty(flag) {
      root.classList.toggle("dirty", !!flag);
      dirty.hidden = !flag;
      if (reset) reset.hidden = !flag;
    },
  };
}
