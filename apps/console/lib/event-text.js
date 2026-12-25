import { memberName } from "./directory.js";
import { errorText, label } from "./labels.js";
import { num } from "./format.js";

const text = {
  "request.accepted": "Nhận yêu cầu", "request.dispatched": "Gửi yêu cầu đi", "request.completed": "Yêu cầu xong",
  "request.failed": "Yêu cầu lỗi", "request.cancelled": "Yêu cầu bị hủy", "request.rejected": "Từ chối yêu cầu",
  "request.retry": "Gửi lại yêu cầu", "request.circuit_open": "Tạm ngừng gửi tới provider vì lỗi liên tiếp",
  "tunnel.tunnel_open": "Mở được đường ra", "tunnel.tunnel_closed": "Đóng đường ra", "tunnel.tunnel_rejected": "Không mở được đường ra",
  "tunnel.route_ready": "Nối được proxy", "tunnel.route_failed": "Proxy không nối được", "tunnel.route_cancelled": "Bỏ lượt thử proxy",
  "tunnel.warm_closed": "Đóng kết nối mở sẵn",
  "fleet.saved": "Lưu nhóm", "fleet.removing": "Bắt đầu gỡ nhóm", "fleet.removed": "Gỡ xong nhóm", "fleet.resumed": "Nhóm chạy tiếp",
  "fleet.paused": "Tạm dừng nhóm", "fleet.retried": "Thử lại nhóm", "fleet.proxy_bound": "Gắn proxy cho provider",
  "fleet.proxy_released": "Gỡ proxy khỏi provider", "fleet.member_verified": "Gọi thử provider",
  "fleet.member_paused": "Dừng provider, cần xử lý", "fleet.member_cooldown": "Provider tạm nghỉ", "fleet.member_closed": "Provider chạy lại bình thường",
  "fleet.request_blocked": "Chặn yêu cầu tới provider chưa sẵn sàng", "fleet.stored_fleet_unreadable": "Không đọc được nhóm đã lưu",
  "router.create_node": "Tạo provider trong 9Router", "router.update_node": "Sửa provider trong 9Router", "router.delete_node": "Xóa provider trong 9Router",
  "router.create_connection": "Tạo kết nối trong 9Router", "router.update_connection": "Sửa kết nối trong 9Router", "router.delete_connection": "Xóa kết nối trong 9Router",
  "router.create_combo": "Tạo combo", "router.update_combo": "Sửa combo", "router.delete_combo": "Xóa combo", "router.set_strategy": "Đặt cách chọn provider",
  "router.observe_failed": "Không đọc được trạng thái 9Router",
  "supply.proxy_state": "Proxy đổi trạng thái", "supply.proxy_added": "Thêm proxy", "supply.proxy_check": "Yêu cầu kiểm tra proxy",
  "supply.proxy_allow": "Cho phép proxy", "supply.proxy_block": "Chặn proxy", "supply.proxy_remove": "Xóa proxy", "supply.source_fetched": "Tải nguồn proxy",
  "system.started": "AnyDrip khởi động", "system.settings_changed": "Ghi cấu hình", "system.queue_pause": "Tạm dừng nhận yêu cầu", "system.queue_resume": "Nhận lại yêu cầu",
  "system.queue_drain": "Ngừng nhận, chờ xong việc", "system.queue_cancel": "Hủy yêu cầu", "system.preset_save": "Lưu bộ giá trị",
  "system.preset_apply": "Dùng bộ giá trị", "system.preset_remove": "Xóa bộ giá trị", "system.runtime_connect": "Đăng nhập 9Router",
  "system.runtime_start": "Chạy 9Router", "system.runtime_stop": "Dừng 9Router", "system.runtime_restart": "Khởi động lại 9Router",
  "system.runtime_update": "Cập nhật 9Router", "system.runtime_rollback": "Đưa 9Router về bản trước", "system.runtime_check": "Tìm bản 9Router mới",
  "system.runtime_restartGateway": "Khởi động lại AnyDrip",
};
const spans = {
  "input.queue": "Chờ trong hàng đợi", "input.request": "Toàn bộ yêu cầu", "input.rejected": "Bị từ chối", "router.attempt": "Gửi sang 9Router",
  "output.forward": "Gửi tới dịch vụ AI", "tunnel.dial": "Thử một proxy", "tunnel.connect": "Mở đường ra", "tunnel.session": "Dùng đường ra",
};
export const spanText = (span) => spans[span.hop + "." + span.name] || [label("hop", span.hop), span.name].filter(Boolean).join(": ");

// Lower case inside a sentence, but names such as HTTP and JSON stay as they are.
const lowered = (text) => (/^\p{Lu}{2}/u.test(text) ? text : text.charAt(0).toLowerCase() + text.slice(1));
// One sentence for a stored event, with the detail that matters. An unknown code is shown unchanged.
export function eventText(row) {
  if (row.area === "trace") return spanText(row) + (row.error ? ": " + lowered(errorText(row.error)) : "");
  const parts = [];
  if (row.from && row.to) parts.push(label("proxy", row.from).toLowerCase() + " sang " + label("proxy", row.to).toLowerCase());
  if (row.source) parts.push(row.source);
  if (row.name && row.area === "system") parts.push(row.name);
  if (typeof row.count === "number") parts.push(num(row.count) + " mục");
  if (row.combo) parts.push(row.combo);
  if (row.model) parts.push(row.model);
  if (row.target) parts.push(row.target);
  if (row.error) parts.push(lowered(errorText(row.error)));
  return (text[row.area + "." + row.event] || [label("area", row.area), row.event].join(": ")) + (parts.length ? ": " + parts.join(", ") : "");
}
export const eventMember = (row) => (row.provider ? memberName(row.provider) : null);
