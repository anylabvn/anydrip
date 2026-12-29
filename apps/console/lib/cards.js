import { h, svg, setText } from "./dom.js";
import { icon } from "./icons.js";

let serial = 0;
const attr = (node, name, value) => { if (node.getAttribute(name) !== value) node.setAttribute(name, value); };

// A rounded state capsule: fixed label plus the current word, coloured by tone.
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
// an optional limit bar and a gradient sparkline.
export function createMetric(title, href, { spark, bars, unit, bar, icon: iconName, sparkFormat, sparkZero = true } = {}) {
  const value = h("span", { class: "v-main" });
  const unitNode = h("span", { class: "v-unit" }, unit || null);
  const sub = h("div", { class: "sub" });
  const titleNode = href ? h("a", { href }, title) : h("span", null, title);
  const head = h("div", { class: "k" }, iconName ? h("span", { class: "k-label" }, icon(iconName, 14), titleNode) : titleNode);
  const fill = bar ? h("i", { class: "limit-fill" }) : null;
  const barNote = bar ? h("div", { class: "limit-note" }) : null;
  const track = bar ? h("div", { class: "limit-bar" }, fill) : null;
  const node = h("div", { class: "card-metric" }, head, h("div", { class: "v" }, value, unitNode), sub, track, barNote);
  let points = null;
  if (spark) {
    const id = "spark-" + ++serial;
    const gradient = svg("linearGradient", { id, x1: "0", y1: "0", x2: "0", y2: "1" },
      svg("stop", { offset: "0%", "stop-color": "currentColor", "stop-opacity": "0.22" }),
      svg("stop", { offset: "100%", "stop-color": "currentColor", "stop-opacity": "0" }));
    const titleEl = svg("title");
    const base = svg("line", { class: "base", x1: "0", x2: "100", y1: "20", y2: "20" });
    const area = svg("path", { class: "fill" });
    const path = svg("path", { class: "line" });
    const dot = svg("circle", { class: "last", r: "1.7", cx: "0", cy: "0", visibility: "hidden" });
    const plot = svg("svg", { role: "img", "aria-label": "Chưa đủ số liệu để vẽ xu hướng", preserveAspectRatio: "none", viewBox: "0 0 100 22" },
      svg("defs", null, gradient), titleEl, base, area, path, dot);
    path.setAttribute("vector-effect", "non-scaling-stroke");
    node.append(h("div", { class: "spark" }, plot));
    points = { path, area, dot, plot, titleEl, id, entered: false };
  }
  const fmt = sparkFormat || ((number) => String(Math.round(number * 100) / 100));
  return {
    node,
    set(text, note, tone) {
      node.classList.remove("tone-ok", "tone-warn", "tone-error");
      if (tone) node.classList.add("tone-" + tone);
      setText(value, text == null ? "" : String(text));
      setText(sub, note || "");
      node.classList.toggle("has-spark", !!spark);
    },
    // value/max draws the limit bar; text is the caption under it.
    setBar(current, max, text, tone) {
      if (!fill) return;
      const unlimited = !(max > 0);
      track.hidden = unlimited;
      barNote.hidden = unlimited;
      if (unlimited) {
        track.barSignature = "";
        track.removeAttribute("role");
        track.removeAttribute("aria-valuenow");
        track.removeAttribute("aria-valuemax");
        track.removeAttribute("aria-label");
        return;
      }
      const share = Math.max(0, Math.min(1, current / max));
      const nextTone = tone || (share >= 0.9 ? "error" : share >= 0.7 ? "warn" : "ok");
      const signature = [current, max, text || "", nextTone].join("|");
      if (track.barSignature === signature) return;
      track.barSignature = signature;
      fill.style.width = (share * 100).toFixed(1) + "%";
      track.classList.remove("tone-ok", "tone-warn", "tone-error");
      track.classList.add("tone-" + nextTone);
      track.setAttribute("role", "progressbar");
      track.setAttribute("aria-valuemin", "0");
      track.setAttribute("aria-valuemax", String(max));
      track.setAttribute("aria-valuenow", String(Math.max(0, Math.min(max, current))));
      track.setAttribute("aria-label", text || "Mức sử dụng");
      setText(barNote, text || "");
    },
    // series is { points: [{t, ...keys}], stepSec }; only numbered samples of `spark` are drawn.
    sparkline(series) {
      if (!points) return;
      const step = (series?.stepSec || 1) * 1000;
      const samples = (series?.points || []).slice(-60).map((point) => ({ t: point.t, v: typeof point[spark] === "number" ? point[spark] : null }));
      const values = samples.map((sample) => sample.v).filter((sample) => sample != null);
      if (values.length < 2) {
        attr(points.path, "d", "");
        attr(points.area, "d", "");
        attr(points.dot, "visibility", "hidden");
        attr(points.plot, "aria-label", "Chưa đủ số liệu để vẽ xu hướng");
        setText(points.titleEl, "Chưa đủ số liệu để vẽ xu hướng");
        return;
      }
      if (!points.entered) {
        points.entered = true;
        points.plot.classList.add("spark-enter");
      }
      const max = Math.max(...values), min = Math.min(...values);
      let lo = 0, hi = Math.max(max, 1);
      if (!sparkZero) {
        const pad = (max - min) * 0.18 || Math.max(1, Math.abs(max) * 0.05);
        lo = Math.max(0, min - pad);
        hi = max + pad;
      }
      // Keep the end dot inside the viewBox so the card edge never clips it.
      const x = (index) => (samples.length === 1 ? 50 : 2 + (index / (samples.length - 1)) * 96);
      const y = (number) => 20 - ((number - lo) / (hi - lo)) * 16;
      const segments = [];
      let current = [], previous = null;
      samples.forEach((sample, index) => {
        if (sample.v == null) { if (current.length) segments.push(current); current = []; previous = null; return; }
        if (previous != null && sample.t - previous > step * 1.6) { if (current.length) segments.push(current); current = []; }
        current.push([x(index), y(sample.v), sample.v]);
        previous = sample.t;
      });
      if (current.length) segments.push(current);
      points.path.classList.toggle("bars", !!bars);
      if (bars) {
        const width = Math.max(0.9, (100 / samples.length) * 0.55);
        attr(points.path, "d", samples.map((sample, index) => (sample.v == null ? "" : "M" + (x(index) - width / 2).toFixed(2) + " 20V" + y(sample.v).toFixed(2) + "h" + width.toFixed(2) + "V20z")).join(""));
        attr(points.area, "d", "");
      } else {
        let line = "", fill = "";
        for (const segment of segments) {
          line += "M" + segment.map(([px, py]) => px.toFixed(2) + " " + py.toFixed(2)).join("L");
          fill += "M" + segment[0][0].toFixed(2) + " 20L" + segment.map(([px, py]) => px.toFixed(2) + " " + py.toFixed(2)).join("L") + "L" + segment.at(-1)[0].toFixed(2) + " 20Z";
        }
        attr(points.path, "d", line);
        attr(points.area, "d", fill);
        attr(points.area, "fill", "url(#" + points.id + ")");
      }
      let lastIndex = samples.length - 1;
      while (lastIndex >= 0 && samples[lastIndex].v == null) lastIndex--;
      if (lastIndex >= 0) {
        attr(points.dot, "cx", x(lastIndex).toFixed(2));
        attr(points.dot, "cy", y(samples[lastIndex].v).toFixed(2));
        attr(points.dot, "visibility", "visible");
      } else {
        attr(points.dot, "visibility", "hidden");
      }
      const text = "Xu hướng " + samples.length + " điểm: hiện tại " + fmt(values.at(-1)) + ", thấp nhất " + fmt(min) + ", cao nhất " + fmt(max);
      attr(points.plot, "aria-label", text);
      setText(points.titleEl, text);
    },
  };
}
