import { h, svg, setText } from "./dom.js";

// A rounded state chip: fixed label plus the current word, coloured by tone.
export function createPill(label) {
  const sub = h("span", { class: "pill-sub" });
  const node = h("span", { class: "pill" }, label, sub);
  return {
    node,
    set(state) {
      node.classList.remove("ok", "warn", "error");
      node.classList.add(state?.tone || "");
      setText(sub, state?.text ? " " + state.text : "");
    },
  };
}

// One metric card: title (optionally a link), a large value, one quiet line of context and a spark.
export function createMetric(title, href, { spark, bars } = {}) {
  const value = h("div", { class: "v" });
  const sub = h("div", { class: "sub" });
  const head = h("div", { class: "k" }, href ? h("a", { href }, title) : h("span", null, title));
  const node = h("div", { class: "card-metric" }, head, value, sub);
  let points = null;
  if (spark) {
    const path = svg("path");
    const band = svg("path", { class: "band" });
    const plot = svg("svg", { "aria-hidden": "true", preserveAspectRatio: "none", viewBox: "0 0 100 22" }, band, path);
    path.setAttribute("vector-effect", "non-scaling-stroke");
    node.append(h("div", { class: "spark" }, plot));
    points = { path, band };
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
    // series is { points: [{t, ...keys}], stepSec }; only numbered samples of `spark` are drawn.
    sparkline(series) {
      if (!points) return;
      const samples = (series?.points || []).filter((point) => typeof point[spark] === "number").slice(-60);
      if (samples.length < 2) {
        points.path.setAttribute("d", "");
        points.band.setAttribute("d", "");
        return;
      }
      const top = Math.max(...samples.map((point) => point[spark]), 1);
      const x = (index) => (index / (samples.length - 1)) * 100;
      const y = (v) => 20 - (v / top) * 16;
      let line = "";
      samples.forEach((point, index) => { line += (index ? "L" : "M") + x(index).toFixed(2) + " " + y(point[spark]).toFixed(2); });
      if (bars) {
        points.path.setAttribute("d", samples.map((point, index) =>
          "M" + x(index).toFixed(2) + " " + y(0) + "V" + y(point[spark]).toFixed(2) + "h0.6").join(""));
      } else {
        points.path.setAttribute("d", line);
        points.band.setAttribute("d", line + "L100 22L0 22Z");
      }
    },
  };
}
