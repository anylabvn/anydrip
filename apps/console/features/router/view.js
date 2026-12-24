import {
  $,
  esc,
  button,
  actions,
  link,
  badge,
  card,
  input,
  view,
} from "../../ui.js";

export function renderRouter(context) {
  const { state, runtime } = context;

  const r = runtime,
    url = state.router + "/dashboard";
  $("#buttons").innerHTML =
    (r.managed
      ? button(
          "rt",
          r.running ? "Dừng" : "Chạy",
          "",
          r.running ? "stop" : "start",
        ) + button("rt", "Khởi động lại", "", "restart")
      : "") +
    `<a class="button primary" target="_blank" rel="noreferrer" href="${esc(url)}">Mở cửa sổ riêng ↗</a>`;
  view.innerHTML =
    (r.managed
      ? card(
          "9Router · " + r.version,
          actions(
            input(
              "password",
              r.setup ? "Tạo mật khẩu riêng" : "Mật khẩu dashboard",
              "",
              "password",
            ) +
              button(
                "connect",
                r.setup ? "Thiết lập và kết nối" : "Kết nối quản trị",
                "primary",
              ) +
              badge(
                r.running ? "Đang chạy" : "Đã dừng",
                r.running ? "ok" : "warn",
              ) +
              link("#settings", "Cổng & cập nhật"),
          ) +
            (r.setup
              ? "<p>Lần đầu chạy, đặt mật khẩu từ 8 ký tự cho bản 9Router riêng.</p>"
              : ""),
        )
      : "") +
    ((r.running && !r.setup) || !r.managed
      ? `<iframe title="9Router dashboard" src="${esc(url)}"></iframe>`
      : "");
}
