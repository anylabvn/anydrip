// Words shown for machine codes. An unknown code is shown as received, never hidden.
const tables = {
  phase: {
    paused: ["Tạm dừng", "muted"], supplying: ["Đang tìm proxy", "info"], provisioning: ["Đang thiết lập", "info"],
    ready: ["Đủ", "ok"], degraded: ["Thiếu provider", "warn"], blocked: ["Dừng, cần xử lý", "error"],
  },
  member: {
    ready: ["Sẵn sàng", "ok"], no_proxy: ["Chờ proxy", "info"], provisioning: ["Đang thiết lập", "info"], cooldown: ["Chờ, tự chạy lại", "info"],
    standby: ["Chuẩn bị thay vào", "info"], replacing: ["Hỏng, đang thay", "error"], broken: ["Hỏng, đã dừng", "error"],
    auth: ["Chờ bạn sửa khóa", "warn"], no_key: ["Chờ bạn đặt khóa", "warn"], paused: ["Tạm dừng", "muted"], removing: ["Đang gỡ", "muted"],
  },
  proxy: {
    usable: ["Dùng được", "ok"], stale: ["Cần kiểm tra lại", "warn"], suspect: ["Vừa trượt kiểm tra", "warn"], cooling: ["Tạm cất sau lỗi", "warn"],
    unchecked: ["Chưa kiểm tra", "muted"], unadmitted: ["Chờ cho phép", "warn"], failed: ["Chưa đạt lần nào", "error"],
    quarantine: ["Trượt liên tiếp", "error"], excluded: ["Loại bị tắt", "muted"], blocked: ["Đã chặn", "muted"],
  },
  request: {
    queued: ["Đang chờ", "warn"], retry: ["Chờ gửi lại", "warn"], sending: ["Đang gửi", "info"], streaming: ["Đang trả lời", "info"],
    done: ["Xong", "ok"], failed: ["Lỗi", "error"], cancelled: ["Đã hủy", "muted"], rejected: ["Bị từ chối", "error"],
  },
  source: {
    updated: ["Đã tải", "ok"], fetching: ["Đang tải", "info"], pending: ["Chờ tải", "info"], new: ["Chưa tải", "muted"],
    disabled: ["Đang tắt", "muted"], error: ["Tải lỗi", "error"],
  },
  severity: { error: ["Lỗi", "error"], warn: ["Cảnh báo", "warn"], info: ["Thông tin", "muted"] },
  area: {
    input: ["Relay đầu vào"], router: ["9Router"], output: ["Relay đầu ra"], proxy: ["Proxy"], supply: ["Cung cấp proxy"],
    fleet: ["Nhóm provider"], system: ["Hệ thống"], request: ["Yêu cầu"], tunnel: ["Đường ra"], trace: ["Bước của yêu cầu"],
  },
  breakage: { proxy: ["Proxy hỏng"], errors: ["Lỗi kết nối liên tiếp"], resource: ["Không ghi được vào 9Router"] },
  route: { ready: ["Tốt", "ok"], recovering: ["Vừa lỗi", "warn"], half_open: ["Đang thử lại", "warn"], cooldown: ["Đang nghỉ", "warn"] },
  hop: { input: ["Relay đầu vào"], router: ["9Router"], output: ["Relay đầu ra"], tunnel: ["Kết nối qua proxy"] },
  match: { exact: ["Khớp mã", "muted"], inferred: ["Suy đoán", "warn"], none: ["Chưa gắn được", "warn"] },
  proxyMode: {
    exclusive: ["Mỗi provider một proxy riêng"], sticky: ["Giữ một proxy, cho phép dùng chung"],
    "round-robin": ["Xoay vòng"], random: ["Ngẫu nhiên"], direct: ["Kết nối thẳng, không qua proxy"],
  },
  strategy: { fallback: ["Lần lượt, chuyển khi lỗi"], "round-robin": ["Chia đều"] },
};

export const label = (table, code) => tables[table][code]?.[0] ?? code ?? null;
export function badge(table, code) {
  if (code == null) return null;
  const [text, tone] = tables[table][code] || [code];
  return { text, tone, title: text, badge: true };
}
export const options = (table, only) => (only ? only.map((code) => [code, tables[table][code]]) : Object.entries(tables[table])).map(([value, [text]]) => ({ value, label: text }));

const errors = {
  timeout: "Hết thời gian chờ", connect: "Không kết nối được", dns: "Không tìm được máy chủ", tls: "Lỗi mã hóa TLS",
  reset: "Kết nối bị ngắt giữa chừng", truncated: "Phản hồi bị cắt ngang", empty: "Phản hồi rỗng", proxy: "Lỗi proxy", transport: "Lỗi đường truyền",
  overload: "Hàng đợi đầy", queue_timeout: "Chờ trong hàng đợi quá lâu", deadline: "Quá thời hạn", draining: "Đang chờ dừng",
  circuit_open: "Đang tạm ngừng gửi", buffer_limit: "Vượt bộ nhớ đệm", cancelled: "Đã hủy", route: "Sai đường dẫn", response: "Phản hồi không hợp lệ",
  unauthorized: "Chưa đăng nhập", auth: "Sai khóa", denied: "Bị cấm", quota: "Hết hạn mức", unavailable: "Dịch vụ tạm ngừng", upstream_error: "Dịch vụ AI báo lỗi",
  provider_unavailable: "Provider chưa sẵn sàng", provider_disabled: "Provider bị tắt", provider_cooldown: "Provider đang nghỉ", provider_paused: "Provider đã dừng",
  proxy_unavailable: "Không có proxy", routes_unavailable: "Hết proxy để thử", connect_timeout: "Nối proxy quá lâu", setup_timeout: "Tìm đường ra quá lâu",
  connect_failed: "Proxy từ chối nối", proxy_connect_failed: "Không tới được proxy", proxy_resolve_failed: "Không tìm được proxy", client_cancelled: "Bên gọi đã hủy",
  content_type: "Sai kiểu nội dung", invalid_json: "JSON hỏng", invalid_sse: "Luồng trả lời hỏng", incomplete: "Trả lời dở dang", tool_incomplete: "Lệnh công cụ dở dang",
  empty_stream: "Luồng trả lời rỗng", empty_choices: "Không có câu trả lời", empty_message: "Câu trả lời rỗng", event_too_large: "Mẩu trả lời quá lớn", temporary: "Lỗi tạm thời",
  probe_failed: "Gọi thử qua proxy không được", probe_mismatch: "Trang kiểm tra trả lời sai", source_unreadable: "Không đọc được danh sách", source_rejected: "Địa chỉ nguồn bị từ chối",
  no_valid_proxies: "Danh sách không có proxy hợp lệ", local_capacity: "Hết chỗ mở kết nối", shutdown: "Đang tắt",
};
export function errorText(code) {
  if (code == null || code === "") return null;
  const http = /^http_(\d{3})$/.exec(code);
  if (http) return "HTTP " + http[1];
  return errors[code] || String(code);
}
// Error cell keeps the original code in the tooltip so it can be searched in events.
export const errorCell = (code) => (code ? { text: errorText(code), tone: "error", title: code } : { text: "\u00a0", title: "" });
export const topError = (list) => {
  const first = [...(list || [])].sort((a, b) => b.count - a.count)[0];
  return first ? { text: errorText(first.code) + " ×" + first.count, tone: "error", title: first.code } : { text: "Không có", tone: "muted" };
};

export const protocols = [["http", "HTTP"], ["https", "HTTPS"], ["socks4", "SOCKS4"], ["socks5", "SOCKS5"]];
