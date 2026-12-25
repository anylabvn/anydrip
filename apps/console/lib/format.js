export const NONE = "—";
const missing = (value) => typeof value !== "number" || !Number.isFinite(value);
const formatters = new Map();
function plain(value, digits) {
  if (!formatters.has(digits))
    formatters.set(digits, new Intl.NumberFormat("vi-VN", { maximumFractionDigits: digits }));
  return formatters.get(digits).format(value);
}

export const num = (value, digits = 0) => (missing(value) ? null : plain(value, digits));
export const rate = (value) => num(value, value < 10 ? 2 : 1);
export const ratio = (part, whole) =>
  missing(part) || !whole ? null : plain((part / whole) * 100, 1) + "%";
export const ofLimit = (value, limit) =>
  missing(value) ? null : plain(value, 0) + (missing(limit) ? "" : " / " + plain(limit, 0));

export function ms(value) {
  if (missing(value)) return null;
  if (value < 1000) return plain(value, value < 10 ? 1 : 0) + " ms";
  if (value < 60000) return plain(value / 1000, value < 10000 ? 2 : 1) + " s";
  return span(value);
}

export function span(value) {
  if (missing(value)) return null;
  const seconds = Math.max(0, Math.round(value / 1000));
  const minutes = Math.floor(seconds / 60), hours = Math.floor(minutes / 60);
  // The smaller part is left out when it is zero.
  const parts = (big, bigName, small, smallName) => big + bigName + (small ? " " + small + smallName : "");
  if (seconds < 60) return seconds + " giây";
  if (minutes < 60) return parts(minutes, " phút", seconds % 60, " giây");
  if (hours < 24) return parts(hours, " giờ", minutes % 60, " phút");
  return parts(Math.floor(hours / 24), " ngày", hours % 24, " giờ");
}

const unitMs = { ms: 1, "giây": 1000, "giờ": 3600000 };
// A value such as 180000 ms in the unit people think in, or "" when it already reads well.
export function readable(value, unit) {
  if (missing(value) || value <= 0) return "";
  if (unit === "KiB" && value >= 1024) return plain(value / 1024, 1) + " MiB";
  if (unit === "MiB" && value >= 1024) return plain(value / 1024, 1) + " GiB";
  const total = value * unitMs[unit];
  if (!total || (unit === "ms" ? value < 1000 : unit === "giây" ? value < 60 : value < 24)) return "";
  return total < 60000 ? plain(total / 1000, 1) + " giây" : span(total);
}

export function bytes(value) {
  if (missing(value)) return null;
  if (value < 1024) return plain(value, 0) + " B";
  if (value < 1048576) return plain(value / 1024, 1) + " KiB";
  if (value < 1073741824) return plain(value / 1048576, 1) + " MiB";
  return plain(value / 1073741824, 2) + " GiB";
}

const two = (value) => String(value).padStart(2, "0");
export function clock(at, seconds = true) {
  if (missing(at) || at <= 0) return null;
  const date = new Date(at);
  const time = two(date.getHours()) + ":" + two(date.getMinutes()) + (seconds ? ":" + two(date.getSeconds()) : "");
  const today = date.toDateString() === new Date().toDateString();
  return today ? time : two(date.getDate()) + "/" + two(date.getMonth() + 1) + " " + time;
}
export const fullTime = (at) => (missing(at) || at <= 0 ? "" : new Date(at).toLocaleString("vi-VN"));

export function ago(at, now = Date.now()) {
  if (missing(at) || at <= 0) return null;
  const delta = now - at;
  if (delta < 2000) return "vừa xong";
  return shortSpan(delta) + " trước";
}
export function until(at, now = Date.now()) {
  if (missing(at) || at <= 0) return null;
  return at <= now ? "ngay bây giờ" : "sau " + shortSpan(at - now);
}
function shortSpan(delta) {
  const seconds = Math.round(delta / 1000);
  if (seconds < 60) return seconds + " giây";
  if (seconds < 3600) return Math.round(seconds / 60) + " phút";
  if (seconds < 86400) return Math.round(seconds / 3600) + " giờ";
  return Math.round(seconds / 86400) + " ngày";
}

// Vietnamese text matches with or without diacritics.
export const fold = (text) =>
  String(text ?? "").toLowerCase().normalize("NFD").replace(/[\u0300-\u036f]/g, "").replace(/đ/g, "d");
