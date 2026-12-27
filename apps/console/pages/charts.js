import { h, button } from "../lib/dom.js";
import { createChart } from "../lib/chart.js";
import { download } from "../lib/dialog.js";
import { chartSpecs } from "./shared.js";

const WINDOWS = [[300, "5 phút"], [900, "15 phút"], [3600, "60 phút"]];
const KEYS = ["t", "inRps", "outRps", "active", "queued", "errors", "p95Ms", "usable"];

// The scope of the console: the same series the cards summarise, drawn large with a time window.
export function mount() {
  const charts = ["rates", "load", "errors", "p95", "usable"].map((name) => createChart(chartSpecs[name]));
  let paused = false, series = null, windowSec = 900;
  const windowSelect = h("select", { "aria-label": "Khoảng thời gian" }, WINDOWS.map(([sec, text]) => h("option", { value: String(sec) }, text)));
  windowSelect.value = "900";
  windowSelect.addEventListener("change", () => { windowSec = Number(windowSelect.value); paint(); });
  const pause = button("Tạm dừng", () => {
    paused = !paused;
    pause.textContent = paused ? "Tiếp tục" : "Tạm dừng";
    if (!paused) paint();
  });
  const exportCsv = button("Xuất CSV", () => {
    if (!series?.points?.length) return;
    const rows = [KEYS.join(","), ...series.points.map((point) => KEYS.map((key) => (key === "t" ? new Date(point.t).toISOString() : point[key] ?? "")).join(","))];
    download("anydrip-bieu-do.csv", rows.join("\n"));
  });
  function slice(source) {
    if (!source?.points?.length) return source;
    const cutoff = source.points.at(-1).t - windowSec * 1000;
    return { ...source, points: source.points.filter((point) => point.t >= cutoff) };
  }
  function paint() {
    const view = slice(series);
    charts.forEach((chart) => chart.update(view));
  }
  const root = h("div", { class: "charts-page" },
    h("p", { class: "page-note" }, "Số liệu gần nhất theo từng khoảng thời gian, cập nhật mỗi giây. Rê chuột hoặc dùng phím trái, phải trên biểu đồ để xem từng thời điểm."),
    h("div", { class: "toolbar" }, h("label", { class: "inline" }, "Khoảng", windowSelect), pause, exportCsv),
    h("div", { class: "charts" }, charts.map((chart) => chart.root)));
  return {
    title: "Biểu đồ",
    root,
    update({ snapshot }) {
      if (!snapshot?.series || paused) return;
      series = snapshot.series;
      paint();
    },
    destroy() { charts.forEach((chart) => chart.destroy()); },
  };
}
