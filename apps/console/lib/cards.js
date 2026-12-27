import { h, svg, setText } from "./dom.js";


// A rounded state chip: fixed label plus the current word, coloured by tone.
export function createPill(label) {
  const sub = h("span", { class: "pill-sub" });
  const node = h("span", { class: "pill" }, label, sub);
  return {
    node,
    set(state) {
      node.classList.remove("ok", "warn", "error", "info");
      if (state?.tone) node.classList.add(state.tone);
      setText(sub, state?.text ? " " + state.text : "");
    },
  };
}

// One metric card: title (optionally a link), a large value with its unit, one quiet line of context,
// an optional limit bar (FOC402 style) and a sparkline.
export function createMetric(title, href, { spark, bars, unit, bar } = {}) {
  const value = h("span", { class: "v-main" });
  const unitNode = h("span", { class: "v-unit" }, unit || null);
  const sub = h("div", { class: "sub" });
  const head = h("div", { class: "k" }, href ? h("a", { href }, title) : h("span", null, title));
  const fill = bar ? h("i", { class: "limit-fill" }) : null;
  const barNote = bar ? h("div", { class: "limit-note" }) : null;
  const track = bar ? h("div", { class: "limit-bar" }, fill) : null;
  const node = h("div", { class: "card-metric" }, head, h("div", { class: "v" }, value, unitNode), sub, track, barNote);
  let points = null;
  if (spark) {
    const path = svg("path");
    const plot = svg("svg", { "aria-hidden": "true", preserveAspectRatio: "none", viewBox: "0 0 100 22" }, path);
    path.setAttribute("vector-effect", "non-scaling-stroke");
    node.append(h("div", { class: "spark" }, plot));
    points = { path };
  }
  return {
    node,
    set(text, note, tone) {
      node.classList.remove("tone-ok", "tone-warn", "tone-error");
      node.classList.add(tone ? "tone-" + tone : "");
      value.replaceChildren(text);
      setText(sub, note || "");
      node.classList.toggle("has-spark", !!spark);
    },
    // value/max draws the limit bar; text is the caption under it.
    setBar(current, max, text, tone) {
      if (!fill) return;
      const unlimited = !(max > 0);
      track.hidden = unlimited;
      barNote.hidden = unlimited;
      if (unlimited) return;
      const share = Math.max(0, Math.min(1, current / max));
      fill.style.width = (share * 100).toFixed(1) + "%";
      track.classList.remove("tone-ok", "tone-warn", "tone-error");
      track.classList.add("tone-" + (tone || (share >= 0.9 ? "error" : share >= 0.7 ? "warn" : "ok")));
      setText(barNote, text || "");
    },
    // series is { points: [{t, ...keys}], stepSec }; only numbered samples of `spark` are drawn.
    sparkline(series) {
      if (!points) return;
      const samples = (series?.points || []).filter((point) => typeof point[spark] === "number").slice(-60);
      if (samples.length < 2) {
        points.path.setAttribute("d", "");
        return;
      }
      const top = Math.max(...samples.map((point) => point[spark]), 1);
      const x = (index) => (index / (samples.length - 1)) * 100;
      const y = (v) => 20 - (v / top) * 16;
      let line = "";
      samples.forEach((point, index) => { line += (index ? "L" : "M") + x(index).toFixed(2) + " " + y(point[spark]).toFixed(2); });
      points.path.setAttribute("d", bars
        ? samples.map((point, index) => "M" + x(index).toFixed(2) + " " + y(0) + "V" + y(point[spark]).toFixed(2) + "h0.6").join("")
        : line);
    },
  };
}
