import { h, button, setText } from "../lib/dom.js";
import { createChart } from "../lib/chart.js";
import { download } from "../lib/dialog.js";
import { icon } from "../lib/icons.js";
import { link } from "../lib/pane.js";
import { clock, ms, num, rate, span } from "../lib/format.js";
import { chartSpecs } from "./shared.js";

const WINDOWS = [[300, "5 phút"], [900, "15 phút"], [3600, "60 phút"]];
const KEYS = ["t", "inRps", "outRps", "active", "queued", "errors", "p95Ms", "usable"];

function stats(points, key) {
  const values = points.map((point) => point[key]).filter((value) => typeof value === "number");
  if (!values.length) return null;
  return { average: values.reduce((sum, value) => sum + value, 0) / values.length, max: Math.max(...values) };
}

// One readable sentence about the whole window, for people who scan text before shapes.
function summarize(view) {
  const points = view?.points || [];
  if (!points.length) return "Chưa có số liệu trong khoảng này.";
  const parts = [points.length + " điểm trong " + span(points.at(-1).t - points[0].t)];
  const into = stats(points, "inRps"), out = stats(points, "outRps"), errors = stats(points, "errors"), p95 = stats(points, "p95Ms");
  if (into) parts.push("Vào TB " + rate(into.average) + " yc/s");
  if (out) parts.push("Ra TB " + rate(out.average) + " yc/s");
  const failed = points.reduce((sum, point) => sum + (point.errors || 0), 0);
  parts.push(num(failed) + " lỗi");
  if (p95) parts.push("p95 TB " + ms(p95.average));
  return parts.join(" · ");
}

// The scope of the console: the same series the cards summarise, drawn large with a time window.
export function mount() {
  const charts = ["rates", "load", "errors", "p95", "usable"].map((name) => createChart(chartSpecs[name]));
  let paused = false, series = null, windowSec = 900, lastAt = 0;
  const windowSelect = h("select", { "aria-label": "Khoảng thời gian" }, WINDOWS.map(([sec, text]) => h("option", { value: String(sec) }, text)));
  windowSelect.value = "900";
  windowSelect.addEventListener("change", () => { windowSec = Number(windowSelect.value); paint(); });
  const liveText = h("span", null, "Trực tiếp");
  const live = h("span", { class: "chart-live" }, h("i", { class: "live-dot" }), liveText);
  const updated = h("span", { class: "chart-updated" });
  const pause = button("Tạm dừng", () => {
    paused = !paused;
    pause.replaceChildren(icon(paused ? "play" : "pause", 14), paused ? "Tiếp tục" : "Tạm dừng");
    live.classList.toggle("paused", paused);
    setText(liveText, paused ? "Đã tạm dừng" : "Trực tiếp");
    if (!paused) paint();
  });
  const exportCsv = button("Xuất CSV", () => {
    const view = slice(series);
    if (!view?.points?.length) return;
    const rows = [KEYS.join(","), ...view.points.map((point) => KEYS.map((key) => (key === "t" ? new Date(point.t).toISOString() : point[key] ?? "")).join(","))];
    download("anydrip-bieu-do.csv", rows.join("\n"));
  });
  const summary = h("p", { class: "chart-summary-bar", "aria-live": "polite" }, "Đang đọc số liệu.");
  function slice(source) {
    if (!source?.points?.length) return source;
    const cutoff = source.points.at(-1).t - windowSec * 1000;
    return { ...source, points: source.points.filter((point) => point.t >= cutoff) };
  }
  function paint() {
    const view = slice(series);
    charts.forEach((chart) => chart.update(view));
    setText(summary, summarize(view));
    setText(updated, lastAt ? "Cập nhật " + clock(lastAt) : "");
  }
  const root = h("div", { class: "charts-page" },
    h("p", { class: "page-note" }, "Số liệu gần nhất theo từng khoảng thời gian, cập nhật mỗi giây. Rê chuột hoặc dùng phím trái, phải trên biểu đồ để xem từng thời điểm; bấm vào chú giải để ẩn hoặc hiện từng chuỗi."),
    h("div", { class: "toolbar chart-toolbar" }, h("label", { class: "inline" }, "Khoảng", windowSelect), pause, exportCsv, h("span", { class: "toolbar-spacer" }), live, updated),
    summary,
    h("div", { class: "charts" }, charts.map((chart) => chart.root)));
  return {
    title: "Biểu đồ",
    links: [link("Tổng quan", "#overview"), link("Yêu cầu", "#requests")],
    root,
    update({ snapshot }) {
      if (!snapshot?.series || paused) return;
      series = snapshot.series;
      lastAt = snapshot.at || Date.now();
      paint();
    },
    destroy() { charts.forEach((chart) => chart.destroy()); },
  };
}
