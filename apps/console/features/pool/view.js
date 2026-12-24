import {
  $,
  all,
  esc,
  pretty,
  button,
  actions,
  badge,
  card,
  line,
  metrics,
  table,
  input,
  select,
  val,
  view,
  api,
} from "../../ui.js";

export async function renderPool(context) {
  const { state, list } = context;

  const s = state;
  $("#buttons").innerHTML =
    button("poolImport", "Nhập proxy") +
    button("poolExport", "Xuất JSON") +
    button("preview", "Đối chiếu 9Router", "primary");
  view.innerHTML =
    metrics([
      ["Đã thu thập", s.total, s.checking + " đang kiểm tra"],
      ["Đạt kiểm tra", s.counts.healthy || 0, s.perMinute + " kiểm tra / phút"],
      ["Đã cách ly", s.counts.quarantine || 0, s.pressure],
      [
        "Đủ điều kiện",
        s.slots.length + " / " + s.config.target,
        "Tin cậy và đã duyệt",
      ],
    ]) +
    card(
      "Trình kiểm tra",
      line("Endpoint thử", esc(s.probe || "Chưa đặt trong Cài đặt")) +
        line("Đang chờ kiểm tra", s.pending),
      badge(s.hold ? "Tạm dừng" : s.running ? "Đang chạy" : "Chờ lệnh") +
        button(
          "scan",
          s.hold ? "Tiếp tục" : s.running ? "Tạm dừng" : "Chạy",
          "",
          s.hold ? "resume" : s.running ? "pause" : "start",
        ) +
        button("scan", "Dừng", "", "stop"),
    ) +
    card(
      "Danh sách proxy",
      actions(
        input("search", "Tìm endpoint, nguồn") +
          select("status", [
            "Tất cả",
            "new",
            "healthy",
            "failed",
            "quarantine",
          ]) +
          button("filter", "Lọc") +
          select("operation", [
            "check",
            "trust",
            "approve",
            "revoke",
            "disable",
            "enable",
            "delete",
          ]) +
          button("bulk", "Áp dụng đã chọn"),
      ) + '<div id="rows"></div>',
    ) +
    card("Lần đồng bộ gần nhất", pretty(s.lastSync));
  await list();
}
export async function renderPoolList(context) {
  const { offset } = context;

  const r = await api("pool", {
    q: val("search"),
    status: val("status") === "Tất cả" ? "" : val("status"),
    offset,
    limit: 40,
  });

  $("#rows").innerHTML =
    '<div class="line">' +
    actions(
      button("prev", "‹") +
        badge(offset + " / " + r.total) +
        button("next", "›", "", r.total),
    ) +
    "</div>" +
    table(
      [
        '<input type="checkbox" id="all" aria-label="Chọn trang">',
        "Endpoint",
        "Health",
        "Điểm",
        "Độ trễ",
        "Quyền",
        "Nguồn",
        "Lỗi",
      ],
      Object.entries(r.items).map(([u, v]) => [
        `<input type="checkbox" class="pick" value="${esc(u)}" aria-label="Chọn ${esc(u)}">`,
        esc(u),
        badge(
          v.status,
          v.status === "healthy" ? "ok" : v.status === "new" ? "" : "bad",
        ),
        v.quality == null ? "—" : v.quality + "%",
        v.ms == null ? "—" : v.ms + " ms",
        badge(
          v.approved ? "Đã duyệt" : v.trusted ? "Tin cậy" : "Chưa duyệt",
          v.approved ? "ok" : "",
        ),
        esc(v.sources.join(", ")),
        esc(v.error),
      ]),
    );
}
