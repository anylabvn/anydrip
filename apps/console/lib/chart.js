import { h, svg, setText } from "./dom.js";
import { NONE, clock } from "./format.js";

const LEFT = 44, RIGHT = 8, TOP = 6, BOTTOM = 17;

function niceCeiling(value) {
  if (!(value > 0)) return 1;
  const power = 10 ** Math.floor(Math.log10(value));
  return [1, 2, 2.5, 5, 10].map((step) => step * power).find((step) => step >= value * 0.999);
}

// lines: [{key, label, tone, bars}] where tone picks a stroke class. format prints values and axis marks.
// whole: axis marks must be integers.
export function createChart({ title, lines, format, whole = false }) {
  const readouts = lines.map((line) => h("b", null, NONE));
  const when = h("span", { class: "chart-when" });
  const legend = h("div", { class: "chart-legend" }, lines.map((line, index) =>
    h("span", null, h("i", { class: "swatch line-" + line.tone }), line.label + " ", readouts[index])), when);
  const plot = svg("svg", { role: "img", "aria-label": title, focusable: "false" });
  const message = h("p", { class: "chart-empty" }, "Chưa có số liệu");
  const area = h("div", { class: "chart-area", tabindex: "0", role: "group", "aria-label": title + ". Phím trái và phải để xem từng thời điểm." }, plot, message);
  const root = h("figure", { class: "chart" }, h("figcaption", null, h("span", { class: "chart-title" }, title), legend), area);
  let points = [], step = 1000, hover = null, geometry = null, cursor = null;

  const hasValue = (point) => lines.some((line) => typeof point[line.key] === "number");
  function showValues() {
    const shown = hover ?? points.length - 1;
    const point = points[shown];
    lines.forEach((line, index) => {
      const value = point?.[line.key];
      setText(readouts[index], typeof value === "number" ? format(value) : NONE);
    });
    setText(when, hover == null || !point ? "" : clock(point.t));
    cursor?.setAttribute("visibility", hover == null ? "hidden" : "visible");
    if (cursor && hover != null && geometry) {
      const x = geometry.x(point.t);
      cursor.setAttribute("x1", x);
      cursor.setAttribute("x2", x);
    }
  }
  function linePath(line, x, y) {
    let path = "", previous = null;
    for (const point of points) {
      const value = point[line.key];
      if (typeof value !== "number") { previous = null; continue; }
      const joined = previous != null && point.t - previous <= step * 1.6;
      path += (joined ? "L" : "M") + x(point.t).toFixed(1) + " " + y(value).toFixed(1) + (joined ? "" : "h0.01");
      previous = point.t;
    }
    return path;
  }
  function barPath(line, x, y, width) {
    const bar = Math.max(1, width - 1);
    return points.filter((point) => point[line.key] > 0)
      .map((point) => "M" + x(point.t).toFixed(1) + " " + y(0).toFixed(1) + "V" + y(point[line.key]).toFixed(1) + "h" + bar.toFixed(1) + "V" + y(0).toFixed(1) + "z").join("");
  }
  function draw() {
    const width = area.clientWidth, height = area.clientHeight;
    const usable = points.some(hasValue);
    message.hidden = usable;
    plot.toggleAttribute("hidden", !usable);
    geometry = null;
    cursor = null;
    if (!usable || width < 80 || height < 40) return showValues();
    plot.setAttribute("viewBox", `0 0 ${width} ${height}`);
    let highest = 0;
    for (const point of points) for (const line of lines) if (point[line.key] > highest) highest = point[line.key];
    let top = niceCeiling(highest);
    if (whole) top = Math.max(top, highest <= 1 ? 1 : 2);
    const first = points[0].t, last = Math.max(points.at(-1).t, first + step);
    const x = (time) => LEFT + ((time - first) / (last - first)) * (width - LEFT - RIGHT);
    const y = (value) => TOP + (1 - value / top) * (height - TOP - BOTTOM);
    geometry = { x, first, last };
    const nodes = [];
    for (const mark of whole && top % 2 ? [0, top] : [0, top / 2, top]) {
      const row = Math.round(y(mark)) + 0.5;
      nodes.push(svg("line", { class: mark ? "guide" : "axis", x1: LEFT, x2: width - RIGHT, y1: row, y2: row }));
      nodes.push(svg("text", { x: LEFT - 5, y: row + 3.5, "text-anchor": "end" }, format(mark)));
    }
    const ticks = width > 420 ? 4 : 3;
    for (let index = 0; index < ticks; index++) {
      const time = first + ((last - first) * index) / (ticks - 1);
      const anchor = index === 0 ? "start" : index === ticks - 1 ? "end" : "middle";
      nodes.push(svg("text", { x: x(time), y: height - 4, "text-anchor": anchor }, clock(time, last - first < 300000)));
    }
    const slot = ((width - LEFT - RIGHT) * step) / (last - first);
    for (const line of lines) {
      nodes.push(svg("path", { class: (line.bars ? "bars line-" : "line line-") + line.tone, d: line.bars ? barPath(line, x, y, Math.min(slot, 8)) : linePath(line, x, y) }));
    }
    cursor = svg("line", { class: "cursor", y1: TOP, y2: height - BOTTOM, visibility: "hidden" });
    nodes.push(cursor);
    plot.replaceChildren(...nodes);
    showValues();
  }
  function pointAt(event) {
    if (!geometry) return null;
    const box = area.getBoundingClientRect();
    const share = (event.clientX - box.left - LEFT) / (box.width - LEFT - RIGHT);
    const time = geometry.first + share * (geometry.last - geometry.first);
    let best = 0;
    points.forEach((point, index) => { if (Math.abs(point.t - time) < Math.abs(points[best].t - time)) best = index; });
    return best;
  }
  const clear = () => { hover = null; showValues(); };
  area.addEventListener("pointermove", (event) => { hover = pointAt(event); showValues(); });
  area.addEventListener("pointerleave", clear);
  area.addEventListener("blur", clear);
  area.addEventListener("keydown", (event) => {
    const move = { ArrowLeft: -1, ArrowRight: 1 }[event.key];
    if (!move || !points.length) return;
    event.preventDefault();
    hover = Math.min(points.length - 1, Math.max(0, (hover ?? points.length - 1) + move));
    showValues();
  });
  const observer = new ResizeObserver(draw);
  observer.observe(area);
  return {
    root,
    update(series) {
      const next = series?.points || [];
      if (next.length === points.length && next.at(-1)?.t === points.at(-1)?.t && next[0]?.t === points[0]?.t) return;
      const held = hover == null ? null : points[hover]?.t;
      points = next;
      step = (series?.stepSec || 1) * 1000;
      if (held != null) {
        const index = points.findIndex((point) => point.t >= held);
        hover = index < 0 ? null : index;
      }
      draw();
    },
    destroy: () => observer.disconnect(),
  };
}
