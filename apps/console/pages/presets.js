import { h, button, setText } from "../lib/dom.js";
import { createTable } from "../lib/table.js";
import { pane } from "../lib/pane.js";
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
    changes.length ? changeTable(changes, ["Đang dùng", "Giá trị mới"]) : h("p", null, "Không có giá trị nào khác với giá trị đang dùng."),
    wrong.length > 0 && h("div", { class: "tone-error" }, "Bỏ qua vì sai giá trị:", h("ul", null, wrong.map((item) => h("li", null, item.spec.label + ": " + item.problem)))),
    unknown.length > 0 && h("p", { class: "tone-warn" }, "Bỏ qua vì không có trong phiên bản này: " + unknown.join(", ") + "."),
  ];
}

export function mount() {
  const row = {
    id: "act", label: "", width: 256,
    make: (item, current) => h("span", { class: "row-actions" }, button("So sánh và dùng", () => use(current())), button("Xuất JSON", () => download(current().name + ".json", JSON.stringify(current().values, null, 2))),
      button("Xóa", async (event) => {
        const control = event.currentTarget;
        if (await confirmAction("Xóa bộ giá trị", "Xóa bộ " + current().name + "? Các thông số đang dùng không đổi.", "Xóa")) { await attempt(control, () => api("presets", { action: "remove", name: current().name }), "Đã xóa bộ giá trị."); read(); }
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
  const problem = h("p", { class: "form-error", role: "alert", hidden: true });
  const file = h("input", { type: "file", accept: ".json,application/json", hidden: true, onchange: async () => { if (file.files[0]) area.value = await file.files[0].text(); file.value = ""; } });
  const compare = button("So sánh và đưa vào", importJson, { class: "primary" });

  async function read() {
    try { table.update((await api("presets", { action: "list" })).presets); }
    catch (error) { table.update([], "Không đọc được: " + error.message); }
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
    const name = field("Tên", h("input", { type: "text" }), "Lưu giá trị đang dùng, không gồm thay đổi chưa ghi.");
    const done = await openDialog({ title: "Lưu bộ giá trị", submitLabel: "Lưu", cancelLabel: "Bỏ qua", body: name.root, submit: async () => {
      if (!name.input.value.trim()) throw Error("Chưa nhập tên.");
      await api("presets", { action: "save", name: name.input.value.trim() });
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
      setText(problem, "Nội dung không phải JSON dạng {\"tên thông số\": giá trị}.");
      problem.hidden = false;
      return area.focus();
    }
    const result = inspect(incoming);
    const done = await openDialog({
      title: "So sánh với giá trị đang dùng", wide: true, body: report(result), submitLabel: result.changes.length ? "Đưa " + result.changes.length + " giá trị vào bản sửa" : null, cancelLabel: "Đóng",
      submit: () => draft.setMany(Object.fromEntries(result.changes.map((change) => [change.key, change.after]))),
    });
    if (done) location.hash = "#config?view=changed";
  }
  const out = (only) => () => { area.value = JSON.stringify(values(only), null, 2); };
  read();
  const stop = draft.subscribe(read);
  return {
    title: "Bộ giá trị và JSON",
    actions: [button("Lưu giá trị đang dùng", save, { class: "primary" })],
    root: h("div", { class: "full presets" },
      h("p", { class: "page-note" }, "Bộ giá trị là các thông số đã lưu để dùng lại; ô JSON để chép ra hoặc dán vào nhiều thông số cùng lúc rồi so sánh với giá trị đang dùng."),
      pane("Bộ giá trị đã lưu", {}, table.root),
      pane("JSON", { tools: [button("Lấy mọi giá trị", out(false)), button("Lấy giá trị khác mặc định", out(true)), button("Mở tệp", () => file.click()), button("Tải về tệp", () => download("anydrip-config.json", area.value || JSON.stringify(values(false), null, 2))), compare], className: "grow" }, problem, area, file)),
    destroy: stop,
  };
}
