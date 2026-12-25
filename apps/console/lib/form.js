import { h } from "./dom.js";

let serial = 0;
// Labelled control with a hint and its own error line.
export function field(name, input, hint) {
  const id = "field-" + ++serial;
  const note = hint && h("small", { id: id + "-hint" }, hint);
  const problem = h("div", { class: "field-error", id: id + "-error", hidden: true });
  input.id = id;
  input.setAttribute("aria-describedby", [note && note.id, problem.id].filter(Boolean).join(" "));
  const root = h("div", { class: "field" }, h("label", { for: id }, name), h("div", { class: "field-input" }, input, note, problem));
  return {
    root, input,
    fail(text) {
      problem.textContent = text || "";
      problem.hidden = !text;
      input.toggleAttribute("aria-invalid", !!text);
    },
  };
}
