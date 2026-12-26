import { num, readable } from "../lib/format.js";

// An integer without a unit is an identifier such as a port, so its digits are not grouped.
const number = (spec, value) => (spec.unit ? num(value) : String(value));

export const same = (a, b) => canonical(a) === canonical(b);
function canonical(value) {
  if (Array.isArray(value)) return JSON.stringify([...value].sort());
  if (value && typeof value === "object")
    return "{" + Object.keys(value).sort().map((key) => JSON.stringify(key) + ":" + canonical(value[key])).join(",") + "}";
  return JSON.stringify(value);
}

// A bound is exact, with the unit people think in next to it when the number is large.
const bound = (spec, value) => number(spec, value) + (spec.unit ? " " + spec.unit : "") + (readable(value, spec.unit) ? " (" + readable(value, spec.unit) + ")" : "");

export function rangeText(spec) {
  if (spec.min == null && spec.max == null) return "";
  if (spec.max == null) return "từ " + bound(spec, spec.min);
  if (spec.min == null) return "đến " + bound(spec, spec.max);
  return bound(spec, spec.min) + " đến " + bound(spec, spec.max);
}

// Returns a sentence when the value does not fit its schema entry, otherwise "".
export function checkValue(spec, value) {
  switch (spec.type) {
    case "integer":
      if (!Number.isInteger(value)) return "Cần một số nguyên" + (rangeText(spec) ? ", " + rangeText(spec) : "") + ".";
      if ((spec.min != null && value < spec.min) || (spec.max != null && value > spec.max)) return "Chỉ nhận " + rangeText(spec) + ".";
      return "";
    case "boolean":
      return typeof value === "boolean" ? "" : "Chỉ nhận bật hoặc tắt.";
    case "enum":
      return spec.options.some((option) => option.value === value) ? "" : "Giá trị không có trong danh sách.";
    case "set":
      return Array.isArray(value) && value.every((item) => spec.options.some((option) => option.value === item)) ? "" : "Có mục không nằm trong danh sách.";
    case "map":
      return checkMap(spec, value);
    default:
      return typeof value === "string" ? "" : "Cần một đoạn chữ.";
  }
}
function checkMap(spec, value) {
  if (!value || typeof value !== "object" || Array.isArray(value)) return "Cần một bảng tên và giá trị.";
  for (const [name, item] of Object.entries(value)) {
    if (!name.trim()) return "Có dòng chưa đặt tên.";
    const fields = spec.entry.type === "object" ? spec.entry.fields.map((field) => [field, item?.[field.key]]) : [[spec.entry, item]];
    for (const [field, part] of fields) {
      const problem = part === undefined ? "" : checkValue(field, part);
      if (problem) return name + ", " + field.label.toLowerCase() + ": " + problem;
    }
  }
  return "";
}

const operators = { "<=": (a, b) => a <= b, "<": (a, b) => a < b, ">=": (a, b) => a >= b, ">": (a, b) => a > b, "!=": (a, b) => a !== b, "==": (a, b) => a === b };
// scale converts the right side into the unit of the left side.
export function brokenRules(rules, read) {
  return (rules || []).filter((rule) => {
    const left = read(rule.left), right = read(rule.right);
    if (left == null || right == null || !operators[rule.op]) return false;
    return !operators[rule.op](left, rule.scale ? right * rule.scale : right);
  });
}

// What a zero or an empty text really does, taken from the schema.
export const zeroMeaning = (spec, value) => (spec.zero && (value === 0 || value === "") ? spec.zero.replace(/\.$/, "") : "");
// A complete value for reading: its meaning when zero, otherwise with unit and a readable equivalent.
export function describe(spec, value) {
  const equal = readable(value, spec.unit);
  return zeroMeaning(spec, value) || display(spec, value) + (spec.unit ? " " + spec.unit : "") + (equal ? " (" + equal + ")" : "");
}
export function display(spec, value) {
  if (value === undefined) return "không có";
  switch (spec.type) {
    case "integer": return number(spec, value);
    case "boolean": return value ? "Bật" : "Tắt";
    case "enum": return spec.options.find((option) => option.value === value)?.label ?? String(value);
    case "set": return Array.isArray(value) ? spec.options.filter((option) => value.includes(option.value)).map((option) => option.label).join(", ") || "không chọn" : String(value);
    case "map": return displayMap(spec, value);
    default: return value === "" ? "để trống" : String(value);
  }
}
function displayMap(spec, value) {
  const entries = Object.entries(value || {});
  if (!entries.length) return "không có mục";
  return entries.map(([name, item]) => name + " = " + (spec.entry.type === "object"
    ? spec.entry.fields.filter((field) => item?.[field.key] != null && !same(item[field.key], field.default)).map((field) => field.label + " " + display(field, item[field.key])).join(", ") || "mặc định"
    : display(spec.entry, item))).join("; ");
}
