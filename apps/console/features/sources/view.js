import {
  $,
  esc,
  pretty,
  button,
  actions,
  card,
  table,
  view,
} from "../../ui.js";

export function renderSources(context) {
  const { state } = context;

  $("#buttons").innerHTML =
    button("srcExport", "Xuất nguồn") +
    button("srcImport", "Nhập nguồn") +
    button("collect", "Thu thập") +
    button("source", "Thêm nguồn", "primary");
  view.innerHTML =
    card(
      "Nguồn thu thập",
      table(
        ["Tên", "URL / File", "Protocol", "Kết quả", "Đạt", ""],
        Object.entries(state.sources).map(([k, v]) => [
          esc(k),
          esc(v.url),
          esc(v.protocol),
          v.enabled ? esc(v.error || v.count || "—") : "Tắt",
          state.bySource[k]?.healthy || 0,
          actions(
            button("source", "Sửa", "", k) +
              button("removeSource", "Xóa", "danger", k),
          ),
        ]),
      ),
    ) +
    '<div class="grid">' +
    card("Theo giao thức", pretty(state.byProtocol)) +
    card("Lỗi kiểm tra", pretty(state.errors)) +
    "</div>";
}
