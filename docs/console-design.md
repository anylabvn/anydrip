# Giao diện console theo mẫu FOC402

Console làm theo bộ ảnh mẫu FOC402 (`UI_Capture_FOC402_SrvCfg`, 45 màn hình, bản `en` và `vn`).
Mẫu là chuẩn; mã chỉ là cách vẽ lại mẫu. Khi sửa giao diện, soát lại từng mục dưới đây và đối chiếu
ảnh chụp với ảnh mẫu trước khi báo xong.

## Khung trang

| Vùng | Mẫu FOC402 | Console |
| --- | --- | --- |
| Thanh trên | ô chọn kết nối + nút đọc lại, Disconnect, Quick stop (đỏ), Save to flash, Configuration ▾, Language, Scope, 4 nút bố cục, logo bên phải | `#topbar`: ô chọn kết nối + ↻, Tạm dừng nhận, Dừng nhanh (đỏ), Ghi cấu hình, Cấu hình ▾, Giao diện ▾, Biểu đồ, 4 nút bố cục, logo AnyDrip |
| Cột trái | mục đánh số 1..n có ▾, trang con thụt vào, trang đang mở nền xanh nhạt | `#tree` (`shell/tree.js`) |
| Đầu trang chính | ô chọn trang kiểu "Motor Setup ▾" | thanh khung `.pane-bar` với `.pane-select` và menu chọn trang |
| Nhiều khung | 4 nút bố cục chia màn chính thành 1–4 khung, mỗi khung có ô chọn trang riêng, nút mở rộng/đóng, khung đang chọn viền xanh | `.panes` + `.pane-box` (`app.js`), trạng thái lưu ở `localStorage` |
| Nội dung | nền trắng, fieldset viền mảnh, bảng tiêu đề xám nhạt | `#view` |
| Thanh dưới | ● Connected xanh đậm, các mục số liệu, 2 ô viền bên phải | `#status` (`shell/statusbar.js`) |

## Tư duy thiết kế và tổ chức thông tin

Học từ cách mẫu FOC402 sắp xếp thông tin, không chỉ chép màu và chữ:

- **Trạng thái trước, số liệu sau.** Đầu trang là hàng viên trạng thái (AnyDrip, 9Router, nhóm, proxy, pool)
  để biết ngay hệ thống đang thế nào. Khi có sự cố, một dải đỏ kiểu "Fault · ..." hiện trên cùng kèm lối
  xử lý ngay cạnh.
- **Mỗi trang một việc.** Tổng quan là màn số liệu trực tiếp (thẻ số + các mục gập). Biểu đồ là màn
  scope riêng (khoảng thời gian, tạm dừng, xuất CSV). Mỗi chặng (vào, 9Router, ra, proxy) có trang riêng.
  Sổ yêu cầu, sự kiện, theo vết, danh sách proxy là các trang bảng. Cấu hình là các trang fieldset.
- **Ít số lớn, nhiều chi tiết gập.** Tối đa 6 thẻ số mỗi trang, mỗi thẻ một số chính, một dòng phụ, một
  thanh giới hạn và một sparkline. Phần còn lại nằm trong mục gập ("▾ Đường đi của yêu cầu", "▾ Nhóm
  provider", "▾ Pool provider", "▾ Vấn đề", "▾ Proxy và tài nguyên") dạng dòng nhãn–giá trị.
- **Thông tin theo lớp.** Tổng quan tóm tắt → trang chặng có bảng số liệu và bảng chính → trang yêu
  cầu/sự kiện/theo vết xem chi tiết → trang cấu hình sửa thông số. Không lặp bảng chi tiết ở tổng quan.
- **Bảng để liệt kê, không để tóm tắt.** Bảng dùng cho danh sách (yêu cầu, sự kiện, proxy, nhóm, đường
  ra); số liệu tóm tắt dùng thẻ số và dòng nhãn–giá trị.
- **Biểu đồ ở trang riêng.** Thẻ số chỉ có sparkline; biểu đồ lớn nằm ở trang Biểu đồ với chọn khoảng
  thời gian, tạm dừng và xuất CSV.
- **Nhiều khung khi cần.** Nút bố cục trên thanh trên chia màn chính thành 1–4 khung như mẫu; mỗi khung
  có ô chọn trang riêng, nút mở rộng và đóng, khung đang chọn có viền xanh. Khung hẹp tự xếp thẻ số và
  biểu đồ còn 2 rồi 1 cột.
- **Mô tả ngắn, câu chữ rõ.** Đầu trang có một dòng mô tả ngắn; cuối mỗi khung có thể có dòng trạng thái
  nói việc vừa xảy ra bằng lời thường.
- **Hành động đặt cạnh dữ liệu.** Nút sửa nằm cạnh số liệu nó tác động (đặt cỡ pool cạnh đề xuất, xóa
  cạnh dòng, đọc lại cạnh nguồn); hành động toàn cục (tạm dừng nhận, dừng nhanh, ghi cấu hình) ở thanh
  trên.
- **Ẩn bớt mục nâng cao.** Mục nâng cao không trộn vào trang thường: mỗi nhóm có nút "Hiện N mục nâng
  cao", form nhóm có mục "Nâng cao" gập lại.
- **Tab để đổi chế độ.** Tab là hàng ô chữ nhật như mẫu (PP | PV | CST | Impedance (MIT) | Duty | Other ▾):
  tab đang chọn nền xanh nhạt, chữ xanh đậm. Tab dùng khi một trang có nhiều chế độ xem — Giám sát |
  Cấu hình của từng chặng, Các nhóm | Cấu hình chung của nhóm provider, Tất cả | Đang chạy | Lỗi | Xong
  của sổ yêu cầu, Mọi mức | Lỗi | Cảnh báo | Thông tin của sổ sự kiện — không dùng để trang trí.

## Trang và tab

Mỗi trang mở đầu bằng dòng mô tả ngắn, rồi hàng viên trạng thái, rồi tab chế độ (nếu có), rồi nội dung.
Bảng dưới đây là cách chia việc của từng trang theo mẫu.

| Trang | Kiểu mẫu FOC402 | Nội dung |
| --- | --- | --- |
| Tổng quan | Realtime Data (`21_realtime_data`) | 5 viên trạng thái, dải sự cố, 6 thẻ số, 5 mục gập: đường đi của yêu cầu, nhóm provider, pool provider, vấn đề, proxy và tài nguyên |
| Biểu đồ | Scope (`22_scope_phase_currents`) | 5 biểu đồ, chọn khoảng 5/15/60 phút, tạm dừng, xuất CSV |
| Relay đầu vào / 9Router / Relay đầu ra / Cung cấp proxy | Realtime Data theo chặng | Viên trạng thái, thẻ số, dòng mô tả, mục gập (số liệu từ lúc khởi động, thời gian xử lý / trả lời / mở kết nối), bảng chính, khung lỗi và thông số liên quan; tab Giám sát \| Cấu hình |
| Yêu cầu | Alarm/Fault Log (`31_alarm_fault_log`) | Viên trạng thái theo trạng thái yêu cầu, tab Tất cả \| Đang chạy \| Lỗi \| Xong, ô tìm, bảng yêu cầu có nút Hủy |
| Sự kiện | Alarm/Fault Log | Viên trạng thái theo mức, tab Mọi mức \| Lỗi \| Cảnh báo \| Thông tin, bộ lọc nơi/nhóm, bảng sự kiện, dòng chi tiết khi chọn |
| Theo vết yêu cầu | Master–detail | Danh sách yêu cầu bên trái; bên phải: viên trạng thái, dòng nhãn–giá trị, mục gập các bước có thanh thời gian, khung sự kiện liên quan |
| Nhóm provider | Danh sách + form fieldset (`04_motor_setup`) | Viên trạng thái theo pha, tab Các nhóm \| Cấu hình chung, bảng nhóm; trang nhóm: viên trạng thái, thẻ số, đề xuất cỡ pool, sơ đồ pool, bảng provider, lịch sử thay |
| Phương án tối ưu | Realtime Data + bảng | Dòng mô tả, 4 thẻ số, khung đề xuất, máy tính tải mong muốn, bảng cỡ pool từng nhóm |
| Danh sách proxy | Danh sách có viên trạng thái | Viên trạng thái Dùng được / Đang kiểm tra / Chờ cho phép / Chưa đạt, bộ lọc, bảng proxy, thao tác hàng loạt |
| Nguồn proxy | Danh sách | Viên trạng thái Đang bật / Đang tắt / Tải lỗi, bảng nguồn |
| Bộ giá trị và JSON | Hai khung | Khung bộ giá trị đã lưu, khung JSON có nút lấy giá trị, mở tệp, tải về, so sánh |
| Tất cả thông số | Limits (`08_limits`) | Fieldset legend trên viền, hai cột, ô số có ▲▼, nút hiện mục nâng cao, thanh lưu |
| Ứng dụng và 9Router | Realtime Data + khung | Viên trạng thái AnyDrip / 9Router / đăng nhập, khung AnyDrip, khung 9Router có nút chạy/dừng/cập nhật, khung thông số liên quan; tab Giám sát \| Cấu hình |

## Màu (nền sáng, lấy từ ảnh mẫu)

| Vai trò | Mã | Token |
| --- | --- | --- |
| Nền | `#ffffff` | `--bg` |
| Nền phụ (tiêu đề bảng, thanh lưu) | `#f7f7f7` | `--panel` |
| Viền thẻ, fieldset, hộp | `#a0a0a0` | `--line` |
| Viền dòng bảng | `#dddddd` | `--line-soft` |
| Viền ô nhập | `#c8c8c8` | `--line-strong` |
| Chữ | `#222222` | `--ink` |
| Xanh chính | `#1976d2` | `--blue` |
| Xanh đậm (chữ, tiêu đề khung) | `#1565c0` | `--blue-hover` |
| Nền chọn / thanh mục | `#e3f2fd` | `--selected`, `--blue-soft` |
| Nền tab đang chọn | `#dbe9fb` | `--tab-on` |
| Viền nền chọn | `#90caf9` | `--blue-line` |
| Xanh lá (ổn) | `#2e7d32` | `--ok-solid` |
| Đỏ (lỗi, dừng nhanh) | `#c62828` | `--error-solid` |
| Cam (cảnh báo) | `#ffb02e` | `--warn-solid` |
| Nút | nền `#f5f5f5`, viền `#d0d0d0` | `--button`, `--button-line` |

Nền tối dùng cùng sắc độ, đổi nền sang `#1e1e1e` / `#252526` và giữ nguyên vai trò màu.

## Chữ

- `Segoe UI` (hệ thống), 13px; số nhỏ 12px; không dùng font tải ngoài.
- Tiêu đề thẻ 13px đậm; số lớn trong thẻ 26px; đơn vị 13px thường.
- Không viết hoa toàn bộ trừ nhãn logo.

## Thành phần

- **Nút**: phẳng, nền xám `#f5f5f5`, viền `#d0d0d0`, bo 2px, cao 26px. Không có nút nền xanh đặc.
  Việc nguy hiểm (Dừng nhanh, Xóa) dùng chữ đỏ đậm. Nút đang chọn (nút bố cục, "Hiện mục nâng cao")
  dùng nền `#e3f2fd`, viền `#90caf9`, chữ `#1565c0`.
- **Ô nhập**: viền `#c8c8c8`, bo 2px, cao 26px, chữ căn trái. Ô số có nút ▲▼ ở mép phải
  (`lib/spin.js`), giữ Shift bước 10 lần.
- **Tab**: ô chữ nhật vuông góc, viền `#c8c8c8`, nền `#f5f5f5`, chữ `#222`; tab đang chọn nền `#dbe9fb`
  (lấy từ ảnh mẫu), viền `#90caf9`, chữ `#1565c0` đậm. Tab là liên kết khi đổi địa chỉ, là nút khi chỉ
  đổi nội dung trang (`lib/tabs.js`).
- **Fieldset**: `<fieldset><legend>` để chú thích nằm trên viền; mô tả nhóm là dòng chữ nhỏ bên trong.
- **Bảng**: tiêu đề nền `#f7f7f7`, viền dưới `#a0a0a0`, dòng kẻ `#dddddd`, hover và dòng chọn `#e3f2fd`.
- **Nhãn trạng thái**: chip nhỏ nền nhạt, viền cùng tông, chữ đậm (xanh lá/xanh dương/cam/đỏ).
- **Viên trạng thái**: viên đặc tròn, chữ trắng đậm, không chấm tròn phía trước.
- **Thẻ số**: viền `#a0a0a0`, bo 3px; tiêu đề, số lớn + đơn vị, dòng phụ, thanh giới hạn 4px (nền
  `#e0e0e0`), chú thích 11px, sparkline nét mảnh màu xanh không tô nền, không chấm cuối.
- **Biểu đồ**: nét mảnh, lưới mảnh, không tô vùng dưới đường.
- **Khung (pane)**: viền `#a0a0a0`, thanh tiêu đề nền `#e3f2fd`, viền dưới `#90caf9`, chữ xanh đậm.
- **Hộp thoại**: thanh tiêu đề có nút ✕ bên phải, nút hành động xám ở góc phải dưới.
- **Menu**: nền trắng, viền `#a0a0a0`, mục đang chọn có dấu ✓ và nền `#e3f2fd`.

## Kiểm tra trước khi báo xong

1. `python tests/console/browser_check.py` — mọi kiểm tra hành vi phải đạt, không lỗi console.
2. `python tests/console/screenshots.py <thư mục> normal` — không báo lỗi bố cục; xem lại ảnh các trang
   đã sửa ở cả 1366 và 1920, sáng và tối.
3. Đặt ảnh chụp cạnh ảnh mẫu tương ứng (Tổng quan ↔ `21_realtime_data`, Biểu đồ ↔ `22_scope_phase_currents`,
   cấu hình ↔ `08_limits`, form nhóm ↔ `04_motor_setup`, bảng ↔ `31_alarm_fault_log`, hộp thoại ↔
   `34_load_defaults_confirm`, trạng thái lỗi ↔ `30_fault_while_running`) và soát cả hai mặt: chữ, màu,
   viền, nút, ô nhập, khoảng cách; và cách tổ chức thông tin (trang nào làm gì, cái gì là thẻ số, cái gì
   gập lại, bảng để làm gì).
4. Chạy lại gateway thật và chụp console thật nếu thay đổi ảnh hưởng dữ liệu sống.
