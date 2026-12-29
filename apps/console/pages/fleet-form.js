import { h, button, setText } from "../lib/dom.js";
import { field } from "../lib/form.js";
import { pickModels } from "./model-picker.js";
import { api } from "../lib/api.js";
import { confirmAction, toast } from "../lib/dialog.js";
import { options, protocols } from "../lib/labels.js";
import { draft } from "../config/draft.js";
import { checkValue, describe, rangeText, same } from "../config/validate.js";
import { fleetHref } from "../shell/routes.js";
import { loadFacts, poolFloor } from "../lib/pool.js";
import { store } from "../lib/store.js";
import { num } from "../lib/format.js";
import { withSpin } from "../lib/spin.js";

// Settings of this group can be overridden per fleet; the override drops the area prefix.
const OVERRIDE_GROUP = "fleet.recovery";
const starting = {
  name: "", enabled: true, count: 5,
  upstream: { kind: "openai-compatible", apiType: "chat", baseUrl: "", keyEnv: "", models: [] },
  proxy: { mode: "exclusive", protocols: [] }, identity: { clientHeader: "X-AnyDrip-Client-Id", machineHeader: "X-AnyDrip-Machine-Id", userAgent: "" }, recovery: {},
};
// Unfinished forms are kept while the page stays open, so visiting another page loses nothing.
const unfinished = new Map();

const read = (object, path) => path.split(".").reduce((value, part) => value?.[part], object);
function write(object, path, value) {
  const parts = path.split("."), last = parts.pop();
  let target = object;
  for (const part of parts) target = target[part] ??= {};
  if (value === undefined) delete target[last];
  else target[last] = value;
}

export function createFleetForm(fleet, onSaved) {
  const id = fleet?.id || "new";
  const original = structuredClone(fleet ? declared(fleet) : starting);
  const value = unfinished.get(id) || structuredClone(original);
  const fields = new Map(), touched = new Set(), errors = new Map();
  const recoverySpecs = (draft.schema?.settings || []).filter((spec) => spec.group === OVERRIDE_GROUP);
  const recoveryByPath = new Map(recoverySpecs.map((spec) => ["recovery." + spec.key.slice(spec.key.indexOf(".") + 1), spec]));
  const changed = () => (same(value, original) ? unfinished.delete(id) : unfinished.set(id, value));
  const isDirty = () => !same(value, original);

  function add(path, name, input, hint, convert = (text) => text.trim(), show = (item) => item ?? "", options = {}) {
    const item = field(name, input, hint, { required: options.required, onReset: () => resetField(path) });
    input.value = show(read(value, path));
    const entry = Object.assign(item, { name, show });
    input.addEventListener("input", () => {
      write(value, path, convert(input.value));
      if (errors.has(path) || touched.has(path)) setError(path, problemOf(path));
      changed();
      refresh();
    });
    input.addEventListener("blur", () => {
      touched.add(path);
      setError(path, problemOf(path));
    });
    fields.set(path, entry);
    return item.root;
  }
  const text = (props = {}) => h("input", { type: "text", spellcheck: "false", autocomplete: "off", ...props });
  const select = (items) => h("select", null, items.map((item) => h("option", { value: item.value }, item.label)));
  const integer = (raw) => (/^\d+$/.test(raw.trim()) ? Number(raw) : raw);

  const apiType = add("upstream.apiType", "Kiểu API", select([{ value: "chat", label: "Chat Completions" }, { value: "responses", label: "Responses" }]));
  const boxes = protocols.map(([code, name]) => {
    const box = h("input", { type: "checkbox", value: code, checked: value.proxy.protocols?.includes(code), onchange: () => {
      value.proxy.protocols = boxes.filter((item) => item.box.checked).map((item) => item.box.value);
      changed();
      refresh();
    } });
    return { box, node: h("label", { class: "check" }, box, name) };
  });
  const protocolDirty = h("span", { class: "field-dirty", hidden: true }, "Đã sửa");
  const protocolReset = button("Đặt lại", () => {
    value.proxy.protocols = structuredClone(original.proxy.protocols || []);
    syncProtocols();
    changed();
    refresh();
  }, { type: "button", class: "link-button field-reset", hidden: true, title: "Trả loại proxy về giá trị ban đầu" });
  const protocolRow = h("div", { class: "field" },
    h("div", { class: "field-label" }, h("span", { class: "field-label-text" }, "Loại proxy"), h("span", { class: "field-marks" }, protocolDirty, protocolReset)),
    h("div", { class: "field-input" }, h("div", { class: "checks" }, boxes.map((item) => item.node)), h("small", null, "Không chọn loại nào: theo cấu hình proxy chung.")));

  const countField = add("count", "Số provider trong pool", text({ inputmode: "numeric", class: "num short" }), "Nhóm hiện một provider duy nhất trong 9Router; số này là pool phục vụ nó. Tối đa 50.", integer);
  const countInput = countField.querySelector("input");
  countField.querySelector(".field-input").prepend(withSpin(countInput, { min: 1, max: 50, step: 1 }));
  const suggestNote = h("small", { class: "pool-hint" });
  const suggestButton = button("Dùng", () => { countInput.value = suggestButton.dataset.value; countInput.dispatchEvent(new Event("input")); }, { type: "button", class: "link-button" });
  countField.querySelector(".field-input").append(h("div", { class: "pool-hint-row" }, suggestNote, suggestButton));
  const main = h("fieldset", null, h("legend", null, "Mục tiêu", h("small", null, "Tên nhóm và quy mô pool phục vụ")),
    add("name", "Tên nhóm", text({ placeholder: "opencode" }), "Ví dụ: opencode. Tên nhóm cũng là tên provider trong 9Router.", undefined, undefined, { required: true }),
    countField);
  const upstream = h("fieldset", null, h("legend", null, "Dịch vụ AI", h("small", null, "Provider mà nhóm này khai báo cho 9Router")),
    add("upstream.kind", "Chuẩn giao tiếp", select([{ value: "openai-compatible", label: "Tương thích OpenAI" }, { value: "anthropic-compatible", label: "Tương thích Anthropic" }])),
    add("upstream.baseUrl", "Địa chỉ API", text({ type: "url", placeholder: "https://opencode.ai/zen/v1" }), "Ví dụ: https://opencode.ai/zen/v1. Địa chỉ gốc của dịch vụ AI, không gồm đường dẫn yêu cầu và không trỏ về 9Router hay bridge của AnyDrip.", undefined, undefined, { required: true }),
    add("upstream.models", "Mô hình", h("textarea", { rows: 3, spellcheck: "false", placeholder: "big-pickle\ndeepseek-v4.1-flash-free" }), "Mỗi dòng một tên. Có thể để trống lúc tạo, rồi tải danh sách khi nhóm đã kết nối.", (raw) => raw.split(/[\n,]/).map((line) => line.trim()).filter(Boolean), (list) => (list || []).join("\n")),
    add("upstream.keyEnv", "Biến môi trường chứa khóa", text({ class: "mono", placeholder: "ANYDRIP_KEY_OPENCODE" }), "Ví dụ: ANYDRIP_KEY_OPENCODE. Nhập tên biến, không nhập khóa. Thêm _{n} ở cuối nếu mỗi provider có khóa riêng. Để trống nếu dịch vụ AI không cần khóa (ví dụ opencode.ai miễn phí)."));
  const proxy = h("fieldset", null, h("legend", null, "Proxy", h("small", null, "Đường ra internet của từng provider")),
    add("proxy.mode", "Cách dùng proxy", select(options("proxyMode"))), protocolRow);

  const recovery = recoverySpecs.map((spec) => {
    const path = "recovery." + spec.key.slice(spec.key.indexOf(".") + 1), shared = draft.saved(spec.key);
    const inherited = describe(spec, shared);
    if (spec.type === "boolean")
      return add(path, spec.label, select([{ value: "", label: "Theo cấu hình chung: " + inherited }, { value: "true", label: "Bật" }, { value: "false", label: "Tắt" }]), spec.description,
        (raw) => (raw === "" ? undefined : raw === "true"), (item) => (item == null ? "" : String(item)));
    if (spec.type === "enum")
      return add(path, spec.label, select([{ value: "", label: "Theo cấu hình chung: " + inherited }, ...spec.options]), spec.description, (raw) => raw || undefined);
    return add(path, spec.label + (spec.unit ? " (" + spec.unit + ")" : ""), text({ inputmode: "numeric", class: "num short", placeholder: String(shared) }), "Để trống: theo cấu hình chung, " + inherited + ". " + spec.description,
      (raw) => (raw.trim() === "" ? undefined : integer(raw)));
  });
  const moreBadge = h("span", { class: "details-badge", hidden: true });
  const more = h("details", { open: Object.keys(value.recovery || {}).length > 0 },
    h("summary", null, "Nâng cao", h("small", null, "Kết nối, nhận dạng và tự phục hồi"), moreBadge),
    h("div", { class: "form-columns" },
      h("fieldset", null, h("legend", null, "Kết nối và nhận dạng", h("small", null, "Hiếm khi cần đổi")), apiType,
        add("identity.clientHeader", "Tiêu đề chứa mã ứng dụng", text({ class: "mono" }), "Mã riêng, cố định của mỗi provider được gửi trong tiêu đề HTTP này."),
        add("identity.machineHeader", "Tiêu đề chứa mã máy", text({ class: "mono" })),
        add("identity.userAgent", "User-Agent", text({ class: "mono" }), "Để trống: giữ nguyên tên mà 9Router gửi.")),
      h("fieldset", null, h("legend", null, "Tự phục hồi", h("small", null, "Mặc định theo cấu hình chung")), recovery.length ? recovery : h("p", { class: "note" }, "Chưa đọc được cấu hình chung."))));

  const summaryTitle = h("h3");
  const summaryList = h("ul", { class: "error-summary-list" });
  const summary = h("div", { class: "error-summary", role: "alert", hidden: true }, summaryTitle, summaryList);
  const problem = h("p", { class: "form-error", role: "alert", hidden: true });
  const status = h("span", { class: "save-status", role: "status", "aria-live": "polite" }, "Chưa có thay đổi.");
  const resetAll = button("Hoàn tác tất cả", resetAllFields, { hidden: true, title: "Trả mọi mục về giá trị ban đầu" });
  const cancel = button("Bỏ qua", async () => {
    if (isDirty() && !(await confirmAction("Bỏ qua thay đổi", "Các thay đổi chưa lưu của nhóm sẽ mất.", "Bỏ qua thay đổi", true, {
      details: ["Các mục đã sửa trong biểu mẫu trở về giá trị đã lưu gần nhất.", "Không có gì được ghi vào cấu hình."],
    }))) return;
    unfinished.delete(id);
    location.hash = fleet ? fleetHref(id) : "#fleets";
  });
  const submit = h("button", { type: "submit", class: "primary" }, fleet ? "Lưu" : "Tạo nhóm");
  const saveHint = h("span", { class: "save-hint", "aria-hidden": "true" }, h("kbd", null, "Ctrl"), h("kbd", null, "S"));
  const bar = h("div", { class: "form-actions save-bar" }, status, resetAll, cancel, submit, saveHint);
  const root = h("form", { class: "fleet-form", novalidate: true, onsubmit: save },
    summary, h("div", { class: "form-columns" }, main, upstream), proxy, more, problem, bar);

  function syncProtocols() {
    for (const item of boxes) item.box.checked = (value.proxy.protocols || []).includes(item.box.value);
  }
  function problemOf(path) {
    if (path === "name") return value.name ? "" : "Chưa nhập tên nhóm.";
    if (path === "count") return Number.isInteger(value.count) && value.count >= 1 ? "" : "Cần một số nguyên từ 1 trở lên.";
    if (path === "upstream.baseUrl") return /^https?:\/\/[^\s/]+/.test(value.upstream.baseUrl) ? "" : "Địa chỉ phải bắt đầu bằng http:// hoặc https://.";
    if (path === "upstream.keyEnv") return !value.upstream.keyEnv || /^ANYDRIP_KEY_(?:[A-Z0-9_]+(?:\{n\})?|\{n\})$/.test(value.upstream.keyEnv) ? "" : "Tên biến bắt đầu bằng ANYDRIP_KEY_, chỉ gồm chữ in hoa, số và dấu gạch dưới.";
    const spec = recoveryByPath.get(path);
    if (!spec) return "";
    const own = read(value, path);
    if (own === undefined) return "";
    const text = checkValue(spec, own);
    return text ? text + (rangeText(spec) && !text.includes(rangeText(spec)) ? " " + rangeText(spec) + "." : "") : "";
  }
  let summaryShape = "";
  function renderSummary() {
    const paths = [...fields.keys()].filter((path) => errors.get(path));
    const next = paths.map((path) => path + ":" + errors.get(path)).join("|");
    if (next === summaryShape) return;
    summaryShape = next;
    const items = paths.map((path) => {
      const entry = fields.get(path);
      const go = () => {
        if (more.contains(entry.root)) more.open = true;
        entry.root.scrollIntoView({ block: "center" });
        entry.input.focus();
      };
      return h("li", null, button(entry.name + ": " + errors.get(path), go, { class: "link-button", onpointerdown: (event) => { event.preventDefault(); go(); } }));
    });
    summary.hidden = !items.length;
    setText(summaryTitle, "Có " + items.length + " mục cần sửa");
    summaryList.replaceChildren(...items);
  }
  function setError(path, text) {
    const entry = fields.get(path);
    if (!entry) return;
    if ((errors.get(path) || "") === text) return;
    if (text) errors.set(path, text); else errors.delete(path);
    entry.fail(text);
    renderSummary();
    updateDirty();
  }
  function updateDirty() {
    let count = 0;
    for (const [path, entry] of fields) {
      const dirty = !same(read(value, path), read(original, path));
      entry.setDirty(dirty);
      if (dirty) count++;
    }
    const protocolsChanged = !same(value.proxy.protocols || [], original.proxy.protocols || []);
    protocolDirty.hidden = !protocolsChanged;
    protocolReset.hidden = !protocolsChanged;
    if (protocolsChanged) count++;
    bar.classList.toggle("active", count > 0);
    setText(status, !count ? "Chưa có thay đổi." : count + " mục đã sửa, chưa lưu." + (errors.size ? " " + errors.size + " chỗ cần sửa." : ""));
    resetAll.hidden = !count;
    const overrides = Object.keys(value.recovery || {}).length;
    moreBadge.hidden = !overrides;
    setText(moreBadge, overrides ? overrides + " mục riêng" : "");
  }
  function resetField(path) {
    const before = read(original, path);
    if (before === undefined) write(value, path, undefined);
    else write(value, path, structuredClone(before));
    const entry = fields.get(path);
    entry.input.value = entry.show(read(value, path));
    touched.delete(path);
    errors.delete(path);
    entry.fail("");
    renderSummary();
    changed();
    refresh();
  }
  function resetAllFields() {
    for (const path of fields.keys()) {
      const before = read(original, path);
      if (before === undefined) write(value, path, undefined);
      else write(value, path, structuredClone(before));
      const entry = fields.get(path);
      entry.input.value = entry.show(read(value, path));
      entry.fail("");
    }
    value.proxy.protocols = structuredClone(original.proxy.protocols || []);
    syncProtocols();
    errors.clear();
    touched.clear();
    problem.hidden = true;
    renderSummary();
    changed();
    refresh();
  }

  // The server merges a saved fleet into the stored one, so a removed override has to be sent as null.
  function payload() {
    const cleared = Object.keys(original.recovery).filter((key) => !(key in value.recovery)).map((key) => [key, null]);
    return { ...value, recovery: { ...value.recovery, ...Object.fromEntries(cleared) } };
  }
  if (fleet) {
    api("router", { action: "providers" }).then(({ nodes, connections }) => {
      const types = new Map(nodes.map((node) => [node.id, node.type]));
      const connection = connections.find((row) => row.name === fleet.name);
      if (!connection || types.get(connection.provider) !== "openai-compatible") return;
      const models = fields.get("upstream.models");
      models.input.after(button("Tải danh sách mô hình", async (event) => {
        const chosen = await pickModels(event.currentTarget, connection.id, value.upstream.models);
        if (!chosen) return;
        models.input.value = chosen.join("\n");
        models.input.dispatchEvent(new Event("input"));
      }));
    }).catch(() => {});
  }
  function refresh() {
    const openai = value.upstream.kind === "openai-compatible";
    apiType.hidden = !openai;
    if (!openai) value.upstream.apiType = "chat";
    protocolRow.hidden = value.proxy.mode === "direct";
    const facts = loadFacts(store.snapshot);
    const suggested = Math.min(draft.saved("fleet.maxMembers") ?? 50, poolFloor(facts));
    suggestNote.textContent = "Đề xuất theo tải hiện tại: " + suggested + " provider (tải đỉnh " + num(facts.peakActive) + " yêu cầu cùng lúc, cộng dự phòng).";
    suggestButton.dataset.value = String(suggested);
    suggestButton.hidden = value.count === suggested;
    updateDirty();
  }
  function check() {
    const wrong = {};
    for (const path of fields.keys()) {
      const text = problemOf(path);
      if (text) wrong[path] = text;
    }
    return wrong;
  }
  function showProblems(wrong) {
    for (const path of fields.keys()) {
      const text = wrong[path] || "";
      if (text) { errors.set(path, text); touched.add(path); }
      else { errors.delete(path); touched.delete(path); }
      fields.get(path).fail(text);
    }
    renderSummary();
    updateDirty();
    const first = [...fields.keys()].find((path) => wrong[path]);
    if (!first) return;
    const entry = fields.get(first);
    if (more.contains(entry.root)) more.open = true;
    entry.root.scrollIntoView({ block: "center" });
    entry.input.focus();
  }
  async function save(event) {
    event?.preventDefault?.();
    if (submit.disabled) return;
    problem.hidden = true;
    const wrong = check();
    showProblems(wrong);
    if (Object.keys(wrong).length) return;
    submit.disabled = true;
    try {
      const saved = (await api("fleets", { action: "save", fleet: payload() })).fleet;
      unfinished.delete(id);
      toast(fleet ? "Đã lưu nhóm." : "Đã tạo nhóm. AnyDrip đang thiết lập.");
      onSaved(saved);
    } catch (error) {
      if (fields.has(error.field)) showProblems({ [error.field]: error.message });
      else { problem.textContent = error.message; problem.hidden = false; }
    } finally {
      submit.disabled = false;
    }
  }

  // Ctrl+S saves this form while it is the active pane; the listener removes itself once the form is gone.
  const onKey = (event) => {
    if (!root.isConnected) { document.removeEventListener("keydown", onKey, true); return; }
    if (!root.closest(".pane-box")?.classList.contains("active") || document.querySelector("dialog[open]")) return;
    if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === "s") {
      event.preventDefault();
      event.stopPropagation();
      save();
    }
  };
  document.addEventListener("keydown", onKey, true);
  const onUnload = (event) => {
    if (!root.isConnected) { window.removeEventListener("beforeunload", onUnload); return; }
    if (isDirty()) event.preventDefault();
  };
  window.addEventListener("beforeunload", onUnload);

  refresh();
  return {
    root,
    destroy() {
      document.removeEventListener("keydown", onKey, true);
      window.removeEventListener("beforeunload", onUnload);
    },
  };
}
// Keeps what the user declares and drops the live status that comes with it.
function declared(fleet) {
  const kept = Object.fromEntries(Object.keys(starting).map((key) => [key, fleet[key] ?? starting[key]]));
  return { id: fleet.id, ...structuredClone(kept) };
}
