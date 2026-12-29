import { h, svg, setText } from "./dom.js";
import { icon } from "./icons.js";
import { NONE, clock, span } from "./format.js";

const RIGHT = 12, TOP = 10, BOTTOM = 22;
let serial = 0;

// Picks a round step and a top that covers the highest value with at most four gridlines.
function niceScale(highest, whole) {
  if (!(highest > 0)) return { top: 1, step: 1 };
  for (const count of [4, 3, 2]) {
    const raw = highest / count;
    const power = 10 ** Math.floor(Math.log10(raw));
    let step = [1, 2, 2.5, 5, 10].map((value) => value * power).find((value) => value >= raw * 0.999) || 10 * power;
    if (whole) step = Math.max(1, Math.ceil(step));
    const top = Math.ceil(highest / step - 1e-9) * step;
    if (top <= highest * 1.45 || count === 2) return { top, step };
  }
  return { top: highest, step: highest / 2 };
}

const tidy = (value) => Number(value.toPrecision(12));

// lines: [{key, label, tone, bars}] where tone picks a stroke class. format prints values and axis marks.
// whole: axis marks must be integers. unit: short unit printed on the axis and in the readout.
export function createChart({ title, lines, format, whole = false, unit = "", emptyHint = "" }) {
  const visible = new Map(lines.map((line) => [line.key, true]));
  const readouts = lines.map(() => h("b", null, NONE));
  const toggles = lines.map((line, index) => {
    const node = h("button", { type: "button", class: "chart-series", "aria-pressed": "true", title: "Bấm để ẩn hoặc hiện " + line.label },
      h("i", { class: "swatch line-" + line.tone }), h("span", null, line.label), readouts[index]);
    node.addEventListener("click", () => {
      const next = !visible.get(line.key);
      visible.set(line.key, next);
      node.setAttribute("aria-pressed", String(next));
      node.classList.toggle("off", !next);
      draw();
    });
    return node;
  });
  const legend = h("div", { class: "chart-legend", role: "group", "aria-label": "Chuỗi số liệu" }, toggles);
  const when = h("span", { class: "chart-when" }, "mới nhất");
  const plot = svg("svg", { role: "img", "aria-label": title, focusable: "false" });
  const messageTitle = h("b", null, "Chưa có số liệu");
  const messageHint = h("span", null, emptyHint || "Số liệu sẽ hiện khi relay nhận yêu cầu.");
  const message = h("p", { class: "chart-empty" }, messageTitle, messageHint);
  const tip = h("div", { class: "chart-tip", hidden: true });
  const live = h("span", { class: "sr-only", "aria-live": "polite" });
  const area = h("div", { class: "chart-area", tabindex: "0", role: "group", "aria-label": title + ". Phím trái và phải để xem từng thời điểm, Home và End tới đầu hoặc cuối." }, plot, message, tip, live);
  const summary = h("p", { class: "chart-summary" });
  const tableHead = h("thead");
  const tableBody = h("tbody");
  const table = h("table", { class: "chart-table", "aria-label": title + " — bảng số liệu" }, tableHead, tableBody);
  const data = h("details", { class: "chart-data" }, h("summary", null, h("span", { class: "caret", "aria-hidden": "true" }, icon("chevronRight", 12)), "Bảng số liệu"), h("div", { class: "chart-table-wrap" }, table));
  const root = h("figure", { class: "chart" }, h("figcaption", null, h("span", { class: "chart-title" }, title), when, legend), area, h("div", { class: "chart-foot" }, summary, data));
  const id = "chart-" + ++serial;
  let points = [], step = 1000, hover = null, geometry = null, cursor = null, dots = [], shownLines = lines, summaryText = "";
  let drawn = false, lastShown = "", animUntil = 0;

  const hasValue = (point) => lines.some((line) => typeof point[line.key] === "number");
  const formatValue = (value) => (typeof value === "number" ? format(value) + (unit ? " " + unit : "") : NONE);

  function buildTable() {
    tableHead.replaceChildren(h("tr", null, h("th", { scope: "col" }, "Thời gian"), ...shownLines.map((line) => h("th", { scope: "col", class: "num" }, line.label + (unit ? " (" + unit + ")" : "")))));
    if (!points.length || !shownLines.length) {
      tableBody.replaceChildren(h("tr", null, h("td", { colspan: String(shownLines.length + 1), class: "muted" }, "Chưa có số liệu.")));
      return;
    }
    const limit = 24, stride = Math.max(1, Math.ceil(points.length / limit));
    const picked = points.filter((_, index) => index % stride === 0 || index === points.length - 1);
    tableBody.replaceChildren(...picked.map((point) => h("tr", null,
      h("td", { class: "mono" }, clock(point.t)),
      ...shownLines.map((line) => h("td", { class: "num" }, formatValue(point[line.key]))))));
  }
  data.addEventListener("toggle", () => { if (data.open) buildTable(); });

  function updateSummary(hasData) {
    if (!hasData) {
      summaryText = "Chưa có số liệu để tóm tắt.";
    } else if (!shownLines.length) {
      summaryText = "Tất cả chuỗi đang ẩn. Bấm vào chú giải để hiện lại.";
    } else {
      const parts = [points.length + " điểm trong " + span(points.at(-1).t - points[0].t)];
      for (const line of shownLines) {
        const values = points.map((point) => point[line.key]).filter((value) => typeof value === "number");
        const label = line.label + (unit ? " (" + unit + ")" : "");
        if (!values.length) { parts.push(label + ": chưa có số liệu"); continue; }
        const average = values.reduce((sum, value) => sum + value, 0) / values.length;
        parts.push(label + ": hiện tại " + format(values.at(-1)) + ", TB " + format(average) + ", cao nhất " + format(Math.max(...values)));
      }
      summaryText = parts.join(" · ");
    }
    setText(summary, summaryText);
    plot.setAttribute("aria-label", title + ". " + summaryText);
    if (data.open) buildTable();
  }

  function showValues() {
    const shown = hover ?? points.length - 1;
    const point = points[shown];
    lines.forEach((line, index) => {
      if (!visible.get(line.key)) { setText(readouts[index], "ẩn"); return; }
      const value = point?.[line.key];
      setText(readouts[index], typeof value === "number" ? format(value) : NONE);
    });
    setText(when, hover != null && point ? clock(point.t) : "mới nhất");
    cursor?.setAttribute("visibility", hover == null ? "hidden" : "visible");
    dots.forEach((dot, index) => {
      if (!dot) return;
      const line = lines[index], value = point?.[line.key];
      const show = hover != null && geometry && visible.get(line.key) && typeof value === "number";
      dot.setAttribute("visibility", show ? "visible" : "hidden");
      if (show) {
        dot.setAttribute("cx", geometry.x(point.t));
        dot.setAttribute("cy", geometry.y(value));
      }
    });
    if (hover != null && point && geometry) {
      const active = lines.filter((line) => visible.get(line.key));
      const day = new Date(point.t).toDateString() === new Date().toDateString() ? "hôm nay" : new Date(point.t).toLocaleDateString("vi-VN");
      tip.hidden = false;
      tip.replaceChildren(
        h("div", { class: "chart-tip-head" }, h("b", null, clock(point.t)), h("span", null, day)),
        ...active.map((line) => h("div", { class: "chart-tip-row" },
          h("i", { class: "swatch line-" + line.tone }), h("span", null, line.label), h("b", null, formatValue(point[line.key])))));
      const x = geometry.x(point.t);
      const flip = x > geometry.width - 170;
      tip.style.left = flip ? "auto" : x + 12 + "px";
      tip.style.right = flip ? geometry.width - x + 12 + "px" : "auto";
      setText(live, clock(point.t) + ": " + active.map((line) => line.label + " " + formatValue(point[line.key])).join(", "));
    } else {
      tip.hidden = true;
      setText(live, "");
    }
  }
  // Smooth path through the samples, breaking at gaps and missing values.
  function segmentsOf(line, x, y) {
    const segments = [];
    let current = [], previous = null;
    for (const point of points) {
      const value = point[line.key];
      if (typeof value !== "number") { if (current.length) segments.push(current); current = []; previous = null; continue; }
      if (previous != null && point.t - previous > step * 1.6) { if (current.length) segments.push(current); current = []; }
      current.push([x(point.t), y(value)]);
      previous = point.t;
    }
    if (current.length) segments.push(current);
    return segments;
  }
  function linePath(line, x, y) {
    let path = "";
    for (const segment of segmentsOf(line, x, y)) {
      if (segment.length === 1) { path += "M" + segment[0][0].toFixed(1) + " " + segment[0][1].toFixed(1) + "h0.01"; continue; }
      path += "M" + segment[0][0].toFixed(1) + " " + segment[0][1].toFixed(1);
      for (let index = 0; index < segment.length - 1; index++) {
        const p0 = segment[Math.max(0, index - 1)], p1 = segment[index], p2 = segment[index + 1], p3 = segment[Math.min(segment.length - 1, index + 2)];
        const c1x = p1[0] + (p2[0] - p0[0]) / 6, c1y = p1[1] + (p2[1] - p0[1]) / 6;
        const c2x = p2[0] - (p3[0] - p1[0]) / 6, c2y = p2[1] - (p3[1] - p1[1]) / 6;
        path += "C" + c1x.toFixed(1) + " " + c1y.toFixed(1) + " " + c2x.toFixed(1) + " " + c2y.toFixed(1) + " " + p2[0].toFixed(1) + " " + p2[1].toFixed(1);
      }
    }
    return path;
  }
  function areaPath(line, x, y) {
    const base = y(0);
    let path = "";
    for (const segment of segmentsOf(line, x, y)) {
      if (segment.length < 2) continue;
      path += "M" + segment[0][0].toFixed(1) + " " + base.toFixed(1) + "L" + segment[0][0].toFixed(1) + " " + segment[0][1].toFixed(1);
      for (let index = 0; index < segment.length - 1; index++) {
        const p0 = segment[Math.max(0, index - 1)], p1 = segment[index], p2 = segment[index + 1], p3 = segment[Math.min(segment.length - 1, index + 2)];
        const c1x = p1[0] + (p2[0] - p0[0]) / 6, c1y = p1[1] + (p2[1] - p0[1]) / 6;
        const c2x = p2[0] - (p3[0] - p1[0]) / 6, c2y = p2[1] - (p3[1] - p1[1]) / 6;
        path += "C" + c1x.toFixed(1) + " " + c1y.toFixed(1) + " " + c2x.toFixed(1) + " " + c2y.toFixed(1) + " " + p2[0].toFixed(1) + " " + p2[1].toFixed(1);
      }
      path += "L" + segment.at(-1)[0].toFixed(1) + " " + base.toFixed(1) + "Z";
    }
    return path;
  }
  function barPath(line, x, y, width) {
    const bar = Math.max(1.5, width - 1);
    return points.filter((point) => point[line.key] > 0)
      .map((point) => "M" + (x(point.t) - bar / 2).toFixed(1) + " " + y(0).toFixed(1) + "V" + y(point[line.key]).toFixed(1) + "h" + bar.toFixed(1) + "V" + y(0).toFixed(1) + "z").join("");
  }
  function draw() {
    const width = area.clientWidth, height = area.clientHeight;
    const hasData = points.some(hasValue);
    shownLines = lines.filter((line) => visible.get(line.key));
    const usable = hasData && shownLines.length > 0 && points.some((point) => shownLines.some((line) => typeof point[line.key] === "number"));
    if (!hasData) {
      setText(messageTitle, "Chưa có số liệu");
      setText(messageHint, emptyHint || "Số liệu sẽ hiện khi relay nhận yêu cầu.");
    } else if (!shownLines.length) {
      setText(messageTitle, "Tất cả chuỗi đang ẩn");
      setText(messageHint, "Bấm vào chú giải để hiện lại.");
    } else {
      setText(messageTitle, "Chưa đủ số liệu trong khoảng này");
      setText(messageHint, "Thử chọn khoảng thời gian dài hơn hoặc chờ thêm vài giây.");
    }
    message.hidden = usable;
    plot.toggleAttribute("hidden", !usable);
    geometry = null;
    cursor = null;
    dots = [];
    updateSummary(hasData);
    if (!usable) { plot.classList.remove("chart-enter"); drawn = false; lastShown = ""; plot.replaceChildren(); showValues(); return; }
    if (width < 80 || height < 40) return showValues();
    let highest = 0;
    for (const point of points) for (const line of shownLines) if (typeof point[line.key] === "number" && point[line.key] > highest) highest = point[line.key];
    const scale = niceScale(highest, whole);
    const top = scale.top;
    const count = Math.max(1, Math.round(top / scale.step));
    const marks = Array.from({ length: count + 1 }, (_, index) => tidy(index * scale.step));
    const labels = marks.map((mark) => (mark === 0 ? "0" : format(mark) + (unit ? " " + unit : "")));
    const left = Math.max(42, Math.min(88, Math.max(...labels.map((text) => text.length * 5.9 + 12))));
    const plotWidth = width - left - RIGHT;
    if (plotWidth < 40) return showValues();
    const firstT = points[0].t, lastT = points.at(-1).t;
    const first = points.length === 1 ? firstT - step / 2 : firstT;
    const last = points.length === 1 ? firstT + step / 2 : Math.max(lastT, firstT + step);
    const x = (time) => left + ((time - first) / (last - first)) * plotWidth;
    const y = (value) => TOP + (1 - value / top) * (height - TOP - BOTTOM);
    geometry = { x, y, first, last, width, left };
    const defs = svg("defs");
    for (const line of shownLines) {
      if (line.bars) continue;
      const gradient = svg("linearGradient", { id: id + "-" + line.tone, x1: "0", y1: "0", x2: "0", y2: "1" },
        svg("stop", { class: "stop stop-" + line.tone, offset: "0%", "stop-opacity": "0.22" }),
        svg("stop", { class: "stop stop-" + line.tone, offset: "100%", "stop-opacity": "0" }));
      defs.append(gradient);
    }
    const nodes = [defs];
    marks.forEach((mark, index) => {
      const row = Math.round(y(mark)) + 0.5;
      nodes.push(svg("line", { class: mark ? "guide" : "axis", x1: left, x2: width - RIGHT, y1: row, y2: row }));
      nodes.push(svg("text", { class: "tick-y", x: left - 7, y: row + 3.5, "text-anchor": "end" }, labels[index]));
    });
    const spanMs = last - first;
    const ticks = Math.max(2, Math.min(7, Math.round(plotWidth / 110)));
    for (let index = 0; index < ticks; index++) {
      const time = first + (spanMs * index) / (ticks - 1);
      const anchor = index === 0 ? "start" : index === ticks - 1 ? "end" : "middle";
      const tx = index === 0 ? left : index === ticks - 1 ? width - RIGHT : x(time);
      if (index > 0 && index < ticks - 1) nodes.push(svg("line", { class: "tick-mark", x1: x(time), x2: x(time), y1: height - BOTTOM, y2: height - BOTTOM + 3 }));
      nodes.push(svg("text", { class: "tick-x", x: tx, y: height - 5, "text-anchor": anchor }, clock(time, spanMs < 300000)));
    }
    const slot = (plotWidth * step) / (last - first);
    for (const line of shownLines) {
      if (line.bars) {
        nodes.push(svg("path", { class: "bars line-" + line.tone, d: barPath(line, x, y, Math.max(1.5, Math.min(slot * 0.6, 9))) }));
      } else {
        nodes.push(svg("path", { class: "area line-" + line.tone, d: areaPath(line, x, y), fill: "url(#" + id + "-" + line.tone + ")" }));
        nodes.push(svg("path", { class: "line line-" + line.tone, d: linePath(line, x, y), pathLength: "1" }));
      }
    }
    cursor = svg("line", { class: "cursor", y1: TOP, y2: height - BOTTOM, visibility: "hidden" });
    nodes.push(cursor);
    dots = lines.map((line) => {
      if (line.bars) return null;
      const dot = svg("circle", { class: "dot line-" + line.tone, r: "3.5", visibility: "hidden" });
      nodes.push(dot);
      return dot;
    });
    // Draw the lines in on the first render and whenever the visible series change; steady polls stay still.
    const shownKey = shownLines.map((line) => line.key).join("|");
    const animate = !drawn || shownKey !== lastShown;
    drawn = true;
    lastShown = shownKey;
    if (animate || performance.now() > animUntil) plot.classList.remove("chart-enter");
    plot.replaceChildren(...nodes);
    if (animate) {
      animUntil = performance.now() + 320;
      plot.classList.add("chart-enter");
    }
    showValues();
  }
  function pointAt(event) {
    if (!geometry) return null;
    const box = area.getBoundingClientRect();
    const share = Math.max(0, Math.min(1, (event.clientX - box.left - geometry.left) / (geometry.width - geometry.left - RIGHT)));
    const time = geometry.first + share * (geometry.last - geometry.first);
    let best = 0;
    points.forEach((point, index) => { if (Math.abs(point.t - time) < Math.abs(points[best].t - time)) best = index; });
    return best;
  }
  const clear = () => { if (hover == null) return; hover = null; showValues(); };
  area.addEventListener("pointermove", (event) => {
    const next = pointAt(event);
    if (next === hover) return;
    hover = next;
    showValues();
  });
  area.addEventListener("pointerleave", clear);
  area.addEventListener("blur", clear);
  area.addEventListener("keydown", (event) => {
    if (!points.length) return;
    const lastIndex = points.length - 1;
    if (event.key === "ArrowLeft" || event.key === "ArrowRight") {
      event.preventDefault();
      hover = Math.min(lastIndex, Math.max(0, (hover ?? lastIndex) + (event.key === "ArrowLeft" ? -1 : 1)));
      showValues();
    } else if (event.key === "Home") {
      event.preventDefault();
      hover = 0;
      showValues();
    } else if (event.key === "End") {
      event.preventDefault();
      hover = lastIndex;
      showValues();
    } else if (event.key === "Escape") {
      event.preventDefault();
      clear();
    }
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
