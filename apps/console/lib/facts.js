import { h } from "./dom.js";
import { patchCell } from "./cell.js";

// Two or three column list of named values. rows: [label, get(source), note(source)?]
export function createFacts(rows, label) {
  const entries = rows.map(([name, get, note]) => {
    const value = h("td", { class: "num" });
    const extra = note ? h("td", { class: "note" }) : null;
    const node = h("tr", null, h("th", { scope: "row" }, name), value, extra || h("td"));
    return { node, value, extra, get, note };
  });
  const root = h("table", { class: "facts", "aria-label": label }, h("tbody", null, entries.map((entry) => entry.node)));
  return {
    root,
    update(source) {
      for (const entry of entries) {
        patchCell(entry.value, entry.get(source));
        if (entry.extra) {
          const note = entry.note(source);
          patchCell(entry.extra, note == null ? { text: "\u00a0", title: "" } : note);
        }
      }
    },
  };
}

export const latencyRows = (pick, format) => [
  ["Trung bình", (source) => format(pick(source)?.avgMs)],
  ["Một nửa nhanh hơn (p50)", (source) => format(pick(source)?.p50Ms)],
  ["95% nhanh hơn (p95)", (source) => format(pick(source)?.p95Ms)],
  ["99% nhanh hơn (p99)", (source) => format(pick(source)?.p99Ms)],
  ["Chậm nhất", (source) => format(pick(source)?.maxMs)],
];
