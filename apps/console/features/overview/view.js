import {
  $,
  esc,
  button,
  link,
  badge,
  card,
  line,
  metrics,
  table,
  view,
} from "../../ui.js";

function chart(context) {
  const { samples } = context;

  const peak = Math.max(1, ...samples.flat());
  const plot = (i) =>
    samples
      .map(
        (v, k) =>
          `${600 - 10 * (samples.length - k - 1)},${145 - (v[i] * 135) / peak}`,
      )
      .join(" ");
  return `<div class="row legend"><span>${peak} req/s</span><span><b class="dot c1">Đến</b>　<b class="dot c2">Đi</b></span></div>
 <svg class="chart" viewBox="0 0 600 150" preserveAspectRatio="none"><path d="M0 10H600M0 55H600M0 100H600M0 145H600" stroke="var(--line)"/><polyline fill="none" stroke="var(--logo)" stroke-width="3" points="${plot(0)}"/><polyline fill="none" stroke="var(--other)" stroke-width="2" stroke-dasharray="6 3" points="${plot(1)}"/></svg>
 <div class="row legend"><span>−60 giây</span><span>−30 giây</span><span>Bây giờ</span></div>`;
}
function liveJobs(context, g) {
  return table(
    ["Harness", "Model", "Trạng thái", "Lần thử", "Chờ", "Tổng", ""],
    g.pending.map((x) => [
      esc(x.harness),
      esc(x.model),
      badge(x.state, x.state === "active" ? "ok" : "warn"),
      x.attempt,
      x.waitMs + " ms",
      x.totalMs + " ms",
      button("cancel", "Hủy", "danger", x.id),
    ]),
    "Không có request đang chờ hoặc xử lý",
  );
}
export function renderOverview(context) {
  const { state, runtime, page, samples } = context;

  const g = state.gateway,
    n = g.success + g.failed;
  $("#buttons").innerHTML =
    badge(
      g.paused ? "Đang tạm dừng" : g.drain ? "Đang xả" : "Đang nhận request",
      g.paused || g.drain ? "warn" : "dot ok",
    ) +
    button(
      g.paused || g.drain ? "resume" : "pause",
      g.paused || g.drain ? "Tiếp tục" : "Tạm dừng",
    ) +
    (page === "queue"
      ? button("drain", "Xả hàng đợi")
      : link("#queue", "Xem hàng đợi"));
  const cards = metrics([
    ["Lưu lượng đến", g.rps + " req/s", g.rpm + " request / phút"],
    [
      "Đang xử lý",
      g.active + " / " + state.config.active,
      g.queued + " đang chờ",
    ],
    [
      "Thành công",
      n ? ((100 * g.success) / n).toFixed(1) + "%" : "—",
      g.success + " hoàn tất · " + g.failed + " lỗi",
    ],
    ["Phản hồi TB", n ? g.avgMs + " ms" : "—", g.retry + " lần thử lại"],
  ]);
  const monitor = card(
    "Trạng thái dịch vụ",
    line("Gateway", badge("Online", "dot ok")) +
      line(
        "9Router",
        runtime.managed
          ? badge(
              runtime.running ? "v" + runtime.version : "Đã dừng",
              runtime.running ? "dot ok" : "warn",
            )
          : badge("Bên ngoài"),
      ) +
      line(
        "Pool đủ điều kiện",
        state.slots.length + " / " + state.config.target,
      ) +
      line(
        "CPU · RAM",
        state.process.cpu.toFixed(1) + "% · " + state.process.ram + " MB",
      ) +
      line("Request đi", g.outRps + " req/s · " + g.outRpm + " rpm"),
  );
  const setup = runtime.managed && runtime.setup && page === "overview";
  const welcome =
    '<div class="welcome"><img src="/anylab-logo.png" alt=""><div><h3>Thiết lập 9Router</h3><small>Đặt mật khẩu cho bản riêng trước khi kết nối provider.</small></div>' +
    link("#router", "Thiết lập ngay →") +
    "</div>";
  view.innerHTML =
    (setup ? welcome : "") +
    cards +
    (page === "overview"
      ? '<div class="split">' +
        card("Lưu lượng request", chart(context), badge("60 giây gần nhất")) +
        monitor +
        "</div>"
      : card(
          "Điều phối",
          line("Thời gian chờ TB", g.avgWait + " ms") +
            line("Upstream TB", g.avgUpstream + " ms") +
            line(
              "Giới hạn",
              state.config.rps + " RPS · " + state.config.rpm + " RPM",
            ) +
            line("Đang chặn", esc(JSON.stringify(g.circuits))),
          link("#settings", "Chỉnh giới hạn"),
        )) +
    card("Request hiện tại", liveJobs(context, g), link("#logs", "Nhật ký")) +
    '<div class="quick">Base URL <code>' +
    esc("http://" + state.listen + "/v1") +
    "</code>" +
    button("copy", "Sao chép") +
    "</div>";
}
