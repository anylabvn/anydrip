import {
  $,
  esc,
  fmt,
  button,
  actions,
  badge,
  card,
  table,
  input,
  area,
  select,
  val,
  view,
  api,
} from "../../ui.js";

export async function renderLogRows(context) {
  const { onRows } = context;

  const logRows = await api("logs", {
    q: val("search"),
    area: val("category") === "Tất cả" ? "" : val("category"),
    limit: 300,
  });
  onRows(logRows);
  $("#events").innerHTML = table(
    [
      "Thời gian",
      "Module",
      "Sự kiện",
      "Trạng thái",
      "Request / Endpoint",
      "Chi tiết",
    ],
    logRows.map((x, i) => [
      fmt(x.at),
      esc(x.area),
      badge(x.event, x.error ? "bad" : x.event === "completed" ? "ok" : ""),
      esc(x.error || x.status || "—"),
      esc(x.id || x.endpoint || x.source || x.name || "—"),
      button("detail", "Xem", "", i),
    ]),
  );
}
export function renderLogs(context) {
  const { logs } = context;

  $("#buttons").innerHTML =
    button("exportLogs", "Xuất kết quả") + button("logs", "Làm mới");
  view.innerHTML = card(
    "Sự kiện gần nhất",
    actions(
      input("search", "ID, model, lỗi…") +
        select("category", [
          "Tất cả",
          "request",
          "health",
          "provider",
          "system",
          "audit",
          "pool",
          "scanner",
          "source",
          "sync",
          "monitor",
          "runtime",
        ]) +
        button("logs", "Tìm kiếm"),
    ) + '<p>Tối đa 300 sự kiện mỗi lần tìm.</p><div id="events"></div>',
  );
  return logs();
}
