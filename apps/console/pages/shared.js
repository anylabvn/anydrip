import { createTable } from "../lib/table.js";
import { pane, link } from "../lib/pane.js";
import { ago, clock, fullTime, ms, num, rate } from "../lib/format.js";
import { badge, errorCell, errorText } from "../lib/labels.js";
import { memberName } from "../lib/directory.js";
import { describe } from "../config/validate.js";
import { draft } from "../config/draft.js";
import { configHref, eventsHref, traceHref } from "../shell/routes.js";

export const chartSpecs = {
  rates: { title: "Yêu cầu mỗi giây", format: rate, unit: "yc/s", emptyHint: "Số liệu sẽ hiện khi relay nhận yêu cầu.", lines: [{ key: "inRps", label: "Vào", tone: "a" }, { key: "outRps", label: "Ra", tone: "b" }] },
  load: { title: "Chạy và chờ", format: num, whole: true, unit: "yêu cầu", emptyHint: "Số yêu cầu đang chạy và đang chờ sẽ hiện khi relay nhận yêu cầu.", lines: [{ key: "active", label: "Đang chạy", tone: "a" }, { key: "queued", label: "Đang chờ", tone: "b" }] },
  errors: { title: "Yêu cầu lỗi", format: num, whole: true, unit: "lỗi", emptyHint: "Chưa có yêu cầu lỗi trong khoảng này.", lines: [{ key: "errors", label: "Lỗi", tone: "error", bars: true }] },
  p95: { title: "Độ trễ p95", format: ms, emptyHint: "p95 cần ít nhất một yêu cầu xong trong khoảng này.", lines: [{ key: "p95Ms", label: "p95", tone: "a" }] },
  usable: { title: "Proxy dùng được", format: num, whole: true, unit: "proxy", emptyHint: "Số proxy dùng được sẽ hiện khi có dữ liệu.", lines: [{ key: "usable", label: "Dùng được", tone: "a" }] },
};
// Current values of the settings that govern a page, each opening its row in the configuration.
export function settingsPane(area) {
  const table = createTable({
    key: (spec) => spec.key, label: "Thông số liên quan", empty: "Chưa đọc được thông số.",
    columns: [
      { id: "name", label: "Thông số", width: 240, get: (spec) => ({ text: spec.label, href: configHref(area, { key: spec.key }), title: spec.description }) },
      { id: "value", label: "Đang dùng", min: 110, num: true, get: (spec) => describe(spec, draft.saved(spec.key)) },
    ],
  });
  const refresh = () => table.update(draft.ready ? draft.schema.settings.filter((spec) => !spec.advanced && draft.areaOf(spec.key) === area) : []);
  const stop = draft.subscribe(refresh);
  refresh();
  return { root: pane("Thông số liên quan", { links: [link("Sửa", configHref(area))] }, table.root), destroy: stop };
}

export function errorsPane(title, eventFilter) {
  const table = createTable({
    key: (row) => row.code, label: title, empty: "Không có lỗi.", sort: { id: "count", dir: "desc" },
    columns: [
      { id: "code", label: "Loại lỗi", min: 150, get: (row) => ({ text: errorText(row.code), title: row.code }), sort: (row) => row.code },
      { id: "count", label: "Số lần", width: 76, num: true, get: (row) => num(row.count), sort: (row) => row.count },
      { id: "last", label: "Lần cuối", width: 104, num: true, get: (row) => ({ text: ago(row.lastAt), title: fullTime(row.lastAt) }), sort: (row) => row.lastAt },
    ],
  });
  return { root: pane(title, { links: [link("Xem sự kiện", eventsHref(eventFilter))] }, table.root), update: (rows) => table.update(rows) };
}

const requestColumns = {
  at: { id: "at", label: "Lúc", width: 70, get: (row) => ({ text: clock(row.at), title: fullTime(row.at) }), sort: (row) => row.at },
  id: { id: "id", label: "Mã", width: 102, get: (row) => ({ text: String(row.id).slice(0, 10), href: traceHref(row.id), mono: true, title: "Xem đường đi của " + row.id, copy: String(row.id), copyLabel: "Chép mã yêu cầu" }) },
  state: { id: "state", label: "Trạng thái", width: 110, get: (row) => badge("request", row.state), sort: (row) => row.state },
  model: { id: "model", label: "Mô hình", width: 124, get: (row) => row.model, sort: (row) => row.model },
  harness: { id: "harness", label: "Ứng dụng", width: 90, get: (row) => row.harness, sort: (row) => row.harness },
  provider: { id: "provider", label: "Provider", width: 96, get: (row) => memberName(row.provider), sort: (row) => memberName(row.provider) },
  queued: { id: "queued", label: "Chờ", width: 60, num: true, get: (row) => ms(row.queuedMs), sort: (row) => row.queuedMs },
  elapsed: { id: "elapsed", label: "Tổng", width: 60, num: true, get: (row) => ms(row.elapsedMs), sort: (row) => row.elapsedMs },
  attempts: { id: "attempts", label: "Gửi", title: "Số lần gửi yêu cầu", width: 54, num: true, get: (row) => ({ text: num(row.attempts), tone: row.attempts > 1 ? "warn" : null }), sort: (row) => row.attempts },
  first: { id: "first", label: "Đầu tiên", title: "Phản hồi đầu: từ lúc gửi tới lúc nhận phần trả lời đầu tiên", width: 68, num: true, get: (row) => ms(row.ttfbMs), sort: (row) => row.ttfbMs },
  status: { id: "status", label: "HTTP", width: 52, num: true, get: (row) => (row.status ? { text: row.status, tone: row.status >= 400 ? "error" : null } : { text: "\u00a0", title: "Chưa trả lời" }), sort: (row) => row.status },
  error: { id: "error", label: "Lỗi", min: 124, wrap: true, get: (row) => errorCell(row.error), sort: (row) => row.error },
};
export function requestTable(names, extra = [], props = {}) {
  const { compact, ...rest } = props;
  const columns = names.map((name) => {
    const column = requestColumns[name];
    if (!compact) return column;
    const widths = { at: 70, state: 116, model: 96 };
    return { ...column, width: widths[name] ?? column.width, min: name === "model" ? 80 : column.min };
  });
  return createTable({
    key: (row) => row.id, label: "Yêu cầu", empty: "Chưa có yêu cầu nào.", sort: { id: "at", dir: "desc" },
    columns: [...columns, ...extra], onOpen: (row) => (location.hash = traceHref(row.id)), ...rest,
  });
}
