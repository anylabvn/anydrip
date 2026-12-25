import { h, setText } from "../lib/dom.js";
import { fold, num } from "../lib/format.js";
import { api } from "../lib/api.js";
import { openDialog, toast } from "../lib/dialog.js";

const names = (data) => {
  const list = Array.isArray(data) ? data : data.models || data.data || [];
  return [...new Set(list.map((item) => (typeof item === "string" ? item : item?.id || item?.model || item?.name)).filter(Boolean))].sort();
};

// Lets the user tick models offered by the provider. Returns the new list, or false when dismissed.
export async function pickModels(control, connection, current) {
  control.disabled = true;
  let offered;
  try {
    offered = names(await api("router", { action: "models", id: connection }));
  } catch (error) {
    toast("Không tải được danh sách mô hình: " + error.message, "error");
    return false;
  } finally {
    control.disabled = false;
  }
  const picked = new Set(current), count = h("span", { class: "note" });
  const all = [...new Set([...current, ...offered])];
  const rows = all.map((name) => {
    const box = h("input", { type: "checkbox", checked: picked.has(name), onchange: () => { box.checked ? picked.add(name) : picked.delete(name); show(); } });
    return { name, node: h("label", { class: "check" }, box, name) };
  });
  const search = h("input", { type: "search", placeholder: "Tìm mô hình", "aria-label": "Tìm mô hình", oninput: show });
  function show() {
    for (const row of rows) row.node.hidden = !fold(row.name).includes(fold(search.value));
    setText(count, "Đã chọn " + num(picked.size) + " / " + num(all.length));
  }
  show();
  return openDialog({
    title: "Chọn mô hình", submitLabel: "Dùng danh sách này", cancelLabel: "Bỏ qua",
    body: all.length ? [h("div", { class: "toolbar plain" }, search, count), h("div", { class: "pick-list" }, rows.map((row) => row.node))] : h("p", null, "Dịch vụ AI không trả về mô hình nào."),
    submit: () => all.filter((name) => picked.has(name)),
  });
}
