import { h, button } from "../lib/dom.js";
import { field } from "../lib/form.js";
import { pickModels } from "./model-picker.js";
import { api } from "../lib/api.js";
import { toast } from "../lib/dialog.js";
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
  const fields = new Map();
  const changed = () => (same(value, original) ? unfinished.delete(id) : unfinished.set(id, value));

  function add(path, name, input, hint, convert = (text) => text.trim(), show = (item) => item ?? "") {
    const item = field(name, input, hint);
    input.value = show(read(value, path));
    input.addEventListener("input", () => { write(value, path, convert(input.value)); item.fail(""); changed(); refresh(); });
    fields.set(path, item);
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
    } });
    return { box, node: h("label", { class: "check" }, box, name) };
  });
  const protocolRow = h("div", { class: "field" }, h("span", { class: "label" }, "Loại proxy"),
    h("div", { class: "field-input" }, h("div", { class: "checks" }, boxes.map((item) => item.node)), h("small", null, "Không chọn loại nào: theo cấu hình proxy chung.")));

  const countField = add("count", "Số provider trong pool", text({ inputmode: "numeric", class: "num short" }), "Nhóm hiện một provider duy nhất trong 9Router; số này là pool phục vụ nó.", integer);
  const countInput = countField.querySelector("input");
  countField.querySelector(".field-input").prepend(withSpin(countInput, { min: 1, max: 50, step: 1 }));
  const suggestNote = h("small", { class: "pool-hint" });
  const suggestButton = button("Dùng", () => { countInput.value = suggestButton.dataset.value; countInput.dispatchEvent(new Event("input")); }, { type: "button", class: "link-button" });
  countField.querySelector(".field-input").append(h("div", { class: "pool-hint-row" }, suggestNote, suggestButton));
  const main = h("fieldset", null, h("legend", null, "Mục tiêu", h("small", null, "Tên nhóm và quy mô pool phục vụ")),
    add("name", "Tên nhóm", text()), countField);
  const upstream = h("fieldset", null, h("legend", null, "Dịch vụ AI", h("small", null, "Provider mà nhóm này khai báo cho 9Router")),
    add("upstream.kind", "Chuẩn giao tiếp", select([{ value: "openai-compatible", label: "Tương thích OpenAI" }, { value: "anthropic-compatible", label: "Tương thích Anthropic" }])),
    add("upstream.baseUrl", "Địa chỉ API", text({ type: "url", placeholder: "https://" })),
    add("upstream.models", "Mô hình", h("textarea", { rows: 3, spellcheck: "false" }), "Mỗi dòng một tên. Có thể để trống lúc tạo, rồi tải danh sách khi nhóm đã kết nối.", (raw) => raw.split(/[\n,]/).map((line) => line.trim()).filter(Boolean), (list) => (list || []).join("\n")),
    add("upstream.keyEnv", "Biến môi trường chứa khóa", text({ class: "mono", placeholder: "ANYDRIP_KEY_TEN" }), "Nhập tên biến, không nhập khóa. Thêm _{n} ở cuối nếu mỗi provider có khóa riêng."));
  const proxy = h("fieldset", null, h("legend", null, "Proxy", h("small", null, "Đường ra internet của từng provider")),
    add("proxy.mode", "Cách dùng proxy", select(options("proxyMode"))), protocolRow);

  const recovery = (draft.schema?.settings || []).filter((spec) => spec.group === OVERRIDE_GROUP).map((spec) => {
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
  const more = h("details", { open: Object.keys(value.recovery || {}).length > 0 }, h("summary", null, "Nâng cao"),
    h("div", { class: "form-columns" },
      h("fieldset", null, h("legend", null, "Kết nối và nhận dạng", h("small", null, "Hiếm khi cần đổi")), apiType,
        add("identity.clientHeader", "Tiêu đề chứa mã ứng dụng", text({ class: "mono" }), "Mã riêng, cố định của mỗi provider được gửi trong tiêu đề HTTP này."),
        add("identity.machineHeader", "Tiêu đề chứa mã máy", text({ class: "mono" })),
        add("identity.userAgent", "User-Agent", text({ class: "mono" }), "Để trống: giữ nguyên tên mà 9Router gửi.")),
      h("fieldset", null, h("legend", null, "Tự phục hồi", h("small", null, "Mặc định theo cấu hình chung")), recovery.length ? recovery : h("p", { class: "note" }, "Chưa đọc được cấu hình chung."))));

  const problem = h("p", { class: "form-error", role: "alert", hidden: true });
  const submit = h("button", { type: "submit", class: "primary" }, fleet ? "Lưu" : "Tạo nhóm");
  const root = h("form", { class: "fleet-form", novalidate: true, onsubmit: save }, h("div", { class: "form-columns" }, main, upstream), proxy, more, problem,
    h("div", { class: "form-actions" }, submit, button("Bỏ qua", () => { unfinished.delete(id); location.hash = fleet ? fleetHref(id) : "#fleets"; }),
      h("span", { class: "note" }, fleet ? "Đổi số lượng chỉ thêm hoặc bớt provider, các provider khác giữ nguyên." : "AnyDrip tự tìm proxy và tạo provider sau khi bấm Tạo nhóm.")));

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
  }
  function check() {
    const wrong = {};
    if (!value.name) wrong.name = "Chưa nhập tên nhóm.";
    if (!Number.isInteger(value.count) || value.count < 1) wrong.count = "Cần một số nguyên từ 1 trở lên.";
    if (!/^https?:\/\/[^\s/]+/.test(value.upstream.baseUrl)) wrong["upstream.baseUrl"] = "Địa chỉ phải bắt đầu bằng http:// hoặc https://.";
    if (!/^ANYDRIP_KEY_[A-Z0-9_]+(\{n\})?$/.test(value.upstream.keyEnv)) wrong["upstream.keyEnv"] = "Tên biến bắt đầu bằng ANYDRIP_KEY_, chỉ gồm chữ in hoa, số và dấu gạch dưới.";
    for (const spec of draft.schema?.settings.filter((item) => item.group === OVERRIDE_GROUP) || []) {
      const path = "recovery." + spec.key.slice(spec.key.indexOf(".") + 1), own = read(value, path);
      const text = own === undefined ? "" : checkValue(spec, own);
      if (text) wrong[path] = text + (rangeText(spec) && !text.includes(rangeText(spec)) ? " " + rangeText(spec) + "." : "");
    }
    return wrong;
  }
  function showProblems(wrong) {
    for (const [path, item] of fields) item.fail(wrong[path]);
    const first = [...fields.keys()].find((path) => wrong[path]);
    if (!first) return;
    if (more.contains(fields.get(first).root)) more.open = true;
    fields.get(first).input.focus();
  }
  async function save(event) {
    event.preventDefault();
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
  refresh();
  return { root };
}
// Keeps what the user declares and drops the live status that comes with it.
function declared(fleet) {
  const kept = Object.fromEntries(Object.keys(starting).map((key) => [key, fleet[key] ?? starting[key]]));
  return { id: fleet.id, ...structuredClone(kept) };
}
