import { h, button, setText } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { pane, link } from "../lib/pane.js";
import { num } from "../lib/format.js";
import { api } from "../lib/api.js";
import { attempt, confirmAction, download, openDialog, toast } from "../lib/dialog.js";
import { draft, loadSettings } from "../config/draft.js";
import { announceRestart, changeTable } from "../config/changes.js";
import { checkValue, same } from "../config/validate.js";
import { field } from "../lib/form.js";

const values = (only) => Object.fromEntries(draft.schema.settings.map((spec) => [spec.key, draft.saved(spec.key)]).filter(([key, value]) => value !== undefined && (!only || !same(value, draft.spec(key).default))));
// A stored set lists only what differs from the defaults, and using it replaces every value.
const whole = (stored) => ({ ...Object.fromEntries(draft.schema.settings.map((spec) => [spec.key, spec.default])), ...stored });
// Splits a set of values into real differences, unknown names and values that do not fit.
function inspect(incoming) {
  const changes = [], unknown = [], wrong = [];
  for (const [key, after] of Object.entries(incoming)) {
    const spec = draft.spec(key);
    if (!spec) { unknown.push(key); continue; }
    const problem = checkValue(spec, after);
    if (problem) wrong.push({ spec, problem });
    else if (!same(after, draft.saved(key))) changes.push({ key, spec, before: draft.saved(key), after });
  }
  return { changes, unknown, wrong };
}
function report({ changes, unknown, wrong }) {
  return [
    h("div", { class: "diff-summary" },
      h("span", { class: "badge tone-info" }, changes.length + " thay đổi"),
      wrong.length > 0 && h("span", { class: "badge tone-error" }, wrong.length + " giá trị sai"),
      unknown.length > 0 && h("span", { class: "badge tone-warn" }, unknown.length + " khóa lạ")),
    changes.length
      ? [h("h3", { class: "diff-title" }, "Sẽ thay đổi"), changeTable(changes, ["Đang dùng", "Giá trị mới"])]
      : h("p", { class: "note" }, "Không có giá trị nào khác với giá trị đang dùng."),
    wrong.length > 0 && h("div", { class: "notice tone-error" },
      h("b", null, "Bỏ qua vì sai giá trị"),
      h("ul", null, wrong.map((item) => h("li", null, item.spec.label + ": " + item.problem, h("code", null, item.spec.key))))),
    unknown.length > 0 && h("div", { class: "notice tone-warn" },
      h("b", null, "Bỏ qua vì không có trong phiên bản này"),
      h("ul", null, unknown.map((key) => h("li", null, h("code", null, key))))),
  ];
}
// A JSON.parse error in words an operator can act on: line and column of the first bad token.
function jsonProblem(error, text) {
  const message = String(error?.message || error);
  if (/unexpected end of json input/i.test(message)) return "nội dung bị cắt giữa chừng hoặc còn trống";
  const match = /position (\d+)/.exec(message);
  if (!match) return message;
  const before = text.slice(0, Number(match[1]));
  const line = before.split("\n").length;
  const column = before.length - before.lastIndexOf("\n");
  const clean = message.replace(/\s*in JSON at position \d+.*$/i, "").replace(/\s*\(line \d+ column \d+\)\s*$/i, "");
  return "dòng " + line + ", cột " + column + ": " + clean;
}
const objectProblem = "Nội dung không phải JSON dạng {\"tên thông số\": giá trị}.";

export function mount() {
  const row = {
    id: "act", label: "", width: 256,
    make: (item, current) => h("span", { class: "row-actions" }, button("So sánh và dùng", () => use(current())), button("Xuất JSON", () => download(current().name + ".json", JSON.stringify(current().values, null, 2))),
      button("Xóa", async (event) => {
        const control = event.currentTarget, name = current().name;
        const agreed = await confirmAction("Xóa bộ giá trị " + name, "Xóa bộ " + name + "? Các thông số đang dùng không đổi.", "Xóa", true, {
          details: ["Bộ giá trị bị xóa khỏi danh sách đã lưu.", "Các thông số đang dùng không đổi.", "Không thể hoàn tác thao tác này."],
        });
        if (agreed) { await attempt(control, () => api("presets", { action: "remove", name }), "Đã xóa bộ giá trị."); read(); }
      })),
  };
  const table = createTable({
    key: (item) => item.name, label: "Bộ giá trị đã lưu", empty: "Chưa lưu bộ giá trị nào.", sort: { id: "name", dir: "asc" },
    columns: [
      { id: "name", label: "Tên", min: 180, get: (item) => item.name, sort: (item) => item.name },
      { id: "count", label: "Khác mặc định", width: 110, num: true, get: (item) => num(Object.keys(item.values).length) },
      { id: "diff", label: "Khác đang dùng", width: 118, num: true, get: (item) => (draft.ready ? num(inspect(whole(item.values)).changes.length) : null) }, row,
    ],
  });
  const area = h("textarea", { class: "mono json", rows: 14, spellcheck: "false", placeholder: "Dán JSON vào đây, hoặc lấy giá trị đang dùng để chỉnh sửa.", "aria-label": "Nội dung JSON" });
  const status = h("div", { class: "json-status", role: "status", "aria-live": "polite" });
  const problem = h("p", { class: "form-error", role: "alert", hidden: true });
  const file = h("input", { type: "file", accept: ".json,application/json", hidden: true, onchange: async () => { if (file.files[0]) { area.value = await file.files[0].text(); updateStatus(); } file.value = ""; } });
  const compare = button("So sánh và đưa vào", importJson, { class: "primary", title: "Ctrl Enter" });

  function updateStatus() {
    const text = area.value.trim();
    if (!text) {
      status.className = "json-status";
      setText(status, "Dán JSON vào ô trên, hoặc bấm Lấy mọi giá trị để bắt đầu. Ctrl Enter để so sánh.");
      return;
    }
    let incoming;
    try {
      incoming = JSON.parse(text);
      if (!incoming || typeof incoming !== "object" || Array.isArray(incoming)) throw Error(objectProblem);
    } catch (error) {
      status.className = "json-status tone-error";
      setText(status, "JSON chưa hợp lệ: " + (error.message === objectProblem ? objectProblem : jsonProblem(error, text)));
      return;
    }
    const keys = Object.keys(incoming).length;
    if (!draft.ready) {
      status.className = "json-status tone-ok";
      setText(status, "JSON hợp lệ · " + keys + " khóa. Ctrl Enter để so sánh.");
      return;
    }
    const result = inspect(incoming);
    const parts = ["JSON hợp lệ", keys + " khóa", result.changes.length + " thay đổi"];
    if (result.wrong.length) parts.push(result.wrong.length + " giá trị sai");
    if (result.unknown.length) parts.push(result.unknown.length + " khóa lạ");
    status.className = "json-status " + (result.wrong.length || result.unknown.length ? "tone-warn" : "tone-ok");
    setText(status, parts.join(" · ") + ". Ctrl Enter để so sánh.");
  }
  area.addEventListener("input", updateStatus);
  area.addEventListener("keydown", (event) => {
    if ((event.ctrlKey || event.metaKey) && event.key === "Enter") { event.preventDefault(); importJson(); }
  });

  function formatJson() {
    problem.hidden = true;
    try {
      const incoming = JSON.parse(area.value);
      if (!incoming || typeof incoming !== "object" || Array.isArray(incoming)) throw Error(objectProblem);
      area.value = JSON.stringify(incoming, null, 2);
    } catch (error) {
      setText(problem, "Không định dạng được: " + (error.message === objectProblem ? objectProblem : jsonProblem(error, area.value)));
      problem.hidden = false;
      area.focus();
    }
    updateStatus();
  }

  async function read() {
    try {
      const { presets } = await api("presets", { action: "list" });
      table.update(presets, "Lưu giá trị đang dùng để dùng lại sau.", presets.length ? null : button("Lưu giá trị đang dùng", save), presets.length ? null : { icon: "presets", title: "Chưa lưu bộ giá trị nào" });
    } catch (error) {
      table.update([], "Không đọc được: " + error.message, [button("Thử lại", read), link("Xem sự kiện lỗi", "#events?level=error")], { icon: "alertCircle", title: "Không đọc được bộ giá trị", tone: "error" });
    }
    updateStatus();
  }
  async function use(preset) {
    const result = inspect(whole(preset.values));
    const done = await openDialog({
      title: "Dùng bộ " + preset.name, wide: true, body: report(result), submitLabel: result.changes.length ? "Dùng " + result.changes.length + " giá trị" : null,
      submit: async () => { const { runtime } = await api("presets", { action: "apply", name: preset.name }); await loadSettings(true); return runtime; },
    });
    if (done) toast("Đã dùng bộ " + preset.name + ".");
    if (done.restarting) announceRestart(done.adminPort);
  }
  async function save() {
    const name = field("Tên", h("input", { type: "text", placeholder: "Ví dụ: ban-dem" }), "Lưu giá trị đang dùng, không gồm thay đổi chưa ghi.", { required: true });
    name.input.addEventListener("input", () => name.fail(""));
    const done = await openDialog({ title: "Lưu bộ giá trị", submitLabel: "Lưu", cancelLabel: "Bỏ qua", body: name.root, submit: async () => {
      const chosen = name.input.value.trim();
      if (!chosen) { name.fail("Chưa nhập tên bộ giá trị."); name.input.focus(); return false; }
      name.fail("");
      await api("presets", { action: "save", name: chosen });
    } });
    if (done) { toast("Đã lưu bộ giá trị."); read(); }
  }
  async function importJson() {
    problem.hidden = true;
    let incoming;
    try {
      incoming = JSON.parse(area.value);
      if (!incoming || typeof incoming !== "object" || Array.isArray(incoming)) throw Error();
    } catch {
      setText(problem, objectProblem);
      problem.hidden = false;
      updateStatus();
      return area.focus();
    }
    const result = inspect(incoming);
    const done = await openDialog({
      title: "So sánh với giá trị đang dùng", wide: true, body: report(result), submitLabel: result.changes.length ? "Đưa " + result.changes.length + " giá trị vào bản sửa" : null, cancelLabel: "Đóng",
      submit: () => draft.setMany(Object.fromEntries(result.changes.map((change) => [change.key, change.after]))),
    });
    if (done) location.hash = "#config?view=changed";
  }
  const out = (only) => () => { area.value = JSON.stringify(values(only), null, 2); updateStatus(); };
  let alive = true;
  read();
  const stop = draft.subscribe(() => { if (alive) { read(); updateStatus(); } });
  return {
    title: "Bộ giá trị và JSON",
    links: [link("Tất cả thông số", "#config")],
    actions: [button("Lưu giá trị đang dùng", save, { class: "primary" })],
    root: h("div", { class: "full presets" },
      h("p", { class: "page-note" }, "Bộ giá trị là các thông số đã lưu để dùng lại; ô JSON để chép ra hoặc dán vào nhiều thông số cùng lúc rồi so sánh với giá trị đang dùng."),
      pane("Bộ giá trị đã lưu", {}, table.root),
      pane("JSON", { tools: [button("Lấy mọi giá trị", out(false)), button("Lấy giá trị khác mặc định", out(true)), button("Mở tệp", () => file.click()), button("Tải về tệp", () => download("anydrip-config.json", area.value || JSON.stringify(values(false), null, 2))), button("Định dạng", formatJson, { title: "Làm gọn JSON trong ô" }), compare], className: "grow" }, problem, area, status, file)),
    destroy() { alive = false; stop(); },
  };
}
