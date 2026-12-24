import { $, esc, js } from "./dom.js";
const input = (id, placeholder, value = "", type = "text") =>
  `<input type="${type}" autocomplete="off" id="${id}" aria-label="${esc(placeholder)}" placeholder="${esc(placeholder)}" value="${esc(value)}">`;
const area = (id, v) =>
  `<textarea aria-label="${id}" id="${id}" spellcheck="false">${esc(typeof v === "string" ? v : js(v))}</textarea>`;
const select = (id, options, current) =>
  `<select aria-label="${id}" id="${id}">${options.map((x) => `<option ${x === current ? "selected" : ""}>${esc(x)}</option>`).join("")}</select>`;
const val = (id) => $("#" + id).value;
const view = $("#view");
const labels = {
  connectMs: "Kết nối 9Router (ms)",
  memoryMiB: "Ngân sách buffer (MiB)",
  graceMs: "Chờ tắt gateway (ms)",
  lowReserve: "Ngưỡng dự phòng thấp",
  monitorQuietSec: "Chờ giữa lần kiểm tra (s)",
  listen: "Địa chỉ gateway",
  gatewayPort: "Cổng gateway",
  adminPort: "Cổng quản trị",
  routerPort: "Cổng 9Router",
  connections: "Kết nối tối đa",
  probe: "URL thử proxy",
  prefix: "Tiền tố API",
  checkHours: "Kiểm tra cập nhật (giờ)",
  autoUpdate: "Tự cài bản mới",
  autoRestart: "Tự phục hồi tiến trình",
  openBrowser: "Mở trình duyệt",
  startRouter: "Khởi chạy 9Router",
  rps: "Request / giây",
  rpm: "Request / phút",
  active: "Đồng thời",
  gapMs: "Khoảng cách (ms)",
  queue: "Cỡ hàng đợi",
  waitMs: "Chờ tối đa (ms)",
  deadlineMs: "Deadline (ms)",
  timeoutMs: "Timeout mỗi lần (ms)",
  retries: "Số lần thử lại",
  backoffMs: "Backoff (ms)",
  retryBudget: "Retry / phút",
  breaker: "Ngưỡng ngắt mạch",
  cooldownMs: "Thời gian ngắt (ms)",
  initialKiB: "Buffer đầu (KiB)",
  bufferKiB: "Buffer tối đa (KiB)",
  checkWorkers: "Worker kiểm tra",
  fetchWorkers: "Worker thu thập",
  target: "Cỡ pool",
  reserve: "Dự phòng",
  quarantine: "Lỗi để cách ly",
  recovery: "Lần đạt để khôi phục",
  freshSec: "Hiệu lực (giây)",
  probeMs: "Timeout proxy (ms)",
  autoTune: "Tự cân chỉnh",
  logRows: "Giới hạn dòng log",
  healthSec: "Kiểm tra pool",
  scanSec: "Kiểm tra dự phòng",
  monitorSec: "Đọc log 9Router",
  fetchSec: "Thu thập nguồn",
  syncSec: "Đồng bộ pool",
  providerSec: "Kiểm tra provider",
};
function fields(obj, keys = Object.keys(obj)) {
  return (
    '<div class="fields">' +
    keys
      .map((k) => {
        const v = obj[k];
        const control =
          typeof v === "boolean"
            ? `<input id="f-${k}" type="checkbox" ${v ? "checked" : ""}>`
            : input(
                "f-" + k,
                labels[k],
                v,
                typeof v === "number" ? "number" : "text",
              );
        return "<label>" + esc(labels[k] || k) + control + "</label>";
      })
      .join("") +
    "</div>"
  );
}
function readFields(obj) {
  return Object.fromEntries(
    Object.entries(obj).map(([k, v]) => {
      const el = $("#f-" + k);
      return [
        k,
        !el
          ? v
          : typeof v === "boolean"
            ? el.checked
            : typeof v === "number"
              ? el.valueAsNumber
              : el.value,
      ];
    }),
  );
}

export { input, area, select, val, view, fields, readFields };
