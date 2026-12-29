# Giao diện console — Relay Console 2.0

Console là một bảng điều khiển vận hành hiện đại cho AnyDrip: nền sáng dịu, thẻ trắng nổi nhẹ, một
màu xanh dương làm điểm nhấn, chữ Inter và số liệu thẳng hàng. Cách tổ chức thông tin học từ mẫu
FOC402 (trạng thái trước, số liệu sau; mỗi trang một việc; bảng để liệt kê; biểu đồ ở trang riêng;
nhiều khung khi cần) nhưng toàn bộ hệ thống hình ảnh, thành phần và tương tác được làm lại.

## Khung trang

| Vùng | Nội dung |
| --- | --- |
| Thanh trên (`#topbar`) | nút ẩn/hiện thanh bên, logo + tên AnyDrip, ô tìm kiếm mở bảng lệnh (`Ctrl K`), viên kết nối trực tiếp, Tạm dừng nhận, Dừng nhanh (đỏ), Ghi cấu hình (kèm số thay đổi chưa ghi), menu Cấu hình, menu Giao diện, chuông Vấn đề (kèm số), nút Phím tắt, nút Mật độ bảng (thoáng/gọn), 4 nút bố cục khung |
| Cột trái (`#tree`) | 5 nhóm có mũi tên gập: Giám sát, Mục tiêu, Proxy, Chẩn đoán, Cấu hình & hệ thống (Tất cả thông số, Bộ giá trị và JSON, Ứng dụng và 9Router); mỗi trang một biểu tượng, trang đang mở có vạch xanh và nền xanh nhạt, trang cha của nhóm đang mở chỉ đổi màu nhẹ; danh sách nhóm provider kèm chấm trạng thái và tỷ lệ sẵn sàng; chân cột chọn nguồn dữ liệu (9Router / AnyDrip) và nút đọc lại. Ở màn hẹp cột trái là ngăn kéo có đầu "Điều hướng" và nút đóng, tự đóng sau khi chọn trang |
| Đầu trang chính | thanh khung `.pane-bar`: ô chọn trang kiểu thả xuống (biểu tượng trang + tên, mục đang mở có dấu ✓), liên kết nhanh tới trang liên quan (chặng trước/sau, cấu hình, danh sách), nút hành động của trang, nút mở rộng/đóng khung |
| Nhiều khung | 4 nút bố cục chia màn chính thành 1–4 khung; mỗi khung có ô chọn trang riêng; khung đang chọn viền xanh; trạng thái lưu trong `localStorage` |
| Nội dung (`#view`) | nền canvas xám xanh rất nhạt có quầng sáng nhẹ; mỗi trang nằm trong một khung trắng bo góc, viền mảnh, bóng nhẹ |
| Thanh dưới (`#status`) | chấm kết nối, Proxy, Nhóm đủ, Pool, số thông số chưa ghi; bên phải là các viên Vào / Ra / Lỗi mỗi giây |

Trên màn hẹp (≤ 900px) cột trái thành ngăn kéo mở bằng nút thanh bên; thanh trên thu gọn còn biểu
tượng; thanh dưới bỏ các viên số liệu và cao 45px để dễ chạm. Trên điện thoại (≤ 680px) mọi nút, ô
nhập, tab, mục điều hướng và hàng bảng đều cao ít nhất 44px (ô nhập dùng cỡ chữ 16px để không bị
trình duyệt phóng to); nút Ghi cấu hình chỉ hiện khi có thay đổi chưa ghi; dưới 380px ẩn logo và viên
kết nối để thanh trên vừa 320px. Nút hành động của trang trong thanh khung xuống hàng riêng, bảng
cuộn ngang có dòng nhắc "Vuốt ngang để xem thêm cột →" và cột đầu dính bên trái (áp dụng theo bề
rộng khung, kể cả khung hẹp ở màn rộng). Hộp thoại thành tấm trượt từ đáy màn hình, bảng lệnh `Ctrl K`
chiếm trọn màn hình, biểu đồ cao 190–210px với nhãn trục 10.5–11px, thanh lưu dính đáy chia hai hàng.
Khung dùng `viewport-fit=cover` và đệm `env(safe-area-inset-*)`; điện thoại xoay ngang (cao ≤ 500px)
thu thanh trên xuống 46px và thanh dưới 36px.

## Tư duy thiết kế

- **Trạng thái trước, số liệu sau.** Đầu trang là hàng viên trạng thái (AnyDrip, 9Router, nhóm,
  proxy, pool) kèm câu tóm tắt sức khỏe ("Hệ thống ổn định" / "Cần chú ý"). Khi có sự cố, dải đỏ
  "Sự cố · …" hiện ngay dưới kèm lối xử lý; chuông trên thanh trên mở danh sách vấn đề đang mở.
- **Mỗi trang một việc.** Tổng quan là màn số liệu trực tiếp; Biểu đồ là màn scope riêng; mỗi chặng
  (vào, 9Router, ra, proxy) có trang riêng với tab Giám sát | Cấu hình; sổ yêu cầu, sự kiện, theo vết,
  danh sách proxy là các trang bảng; cấu hình là các fieldset.
- **Ít số lớn, nhiều chi tiết gập.** Tối đa 6 thẻ số mỗi trang; mỗi thẻ có biểu tượng, số chính, dòng
  phụ, thanh giới hạn và sparkline có tô chuyển sắc. Phần còn lại nằm trong mục gập.
- **Bảng để liệt kê.** Cột có bề rộng cố định theo nội dung (`table-layout: fixed`), tiêu đề dính khi
  cuộn bên trong khung, dòng kẻ mảnh, hover và dòng chọn xanh nhạt có vạch xanh bên trái; số căn
  phải với chữ số đều, mã và địa chỉ dùng chữ đơn cách; cột dài cắt bằng dấu ba chấm kèm `title`
  (chỉ cột mô tả như Nội dung, Lý do được xuống dòng); cột `wide` tự ẩn khi khung hẹp để bảng không
  phải cuộn ngang ở màn hình rộng. Mỗi bảng có đếm dòng ("x / y dòng", "n nhóm", "n nguồn"),
  tiêu đề sắp xếp chỉ hiện mũi tên ở cột đang sắp xếp và mờ dần khi rê, nút chép mã/địa chỉ hiện khi
  rê dòng, phím `↑` `↓` `Home` `End` `Enter` điều hướng dòng. Trên màn hẹp bảng cuộn ngang trong
  khung với cột đầu dính bên trái; trang danh sách chiếm trọn khung để thanh công cụ đứng yên còn
  bảng cuộn dưới tiêu đề của nó.
- **Biểu đồ ở trang riêng.** Nét cong mượt, tô chuyển sắc dưới đường, lưới mảnh, trục tung có đơn vị
  và mốc tròn, trục thời gian đủ dày theo bề rộng; chú giải vừa là số hiện tại vừa là nút bật/tắt từng
  chuỗi; hộp đọc số nổi ghi giờ, ngày và mọi chuỗi kèm đơn vị; bàn phím trái/phải xem từng thời điểm,
  Home/End tới đầu/cuối, Esc xóa con trỏ, vùng `aria-live` đọc thời điểm đang xem; chọn 5/15/60 phút,
  tạm dừng (kèm nhãn Trực tiếp / Đã tạm dừng và giờ cập nhật), xuất CSV đúng khoảng đang xem; thanh tóm
  tắt bằng chữ cho cả khoảng; mỗi biểu đồ có dòng tóm tắt (hiện tại, trung bình, cao nhất) và mục
  "Bảng số liệu" gập được; trạng thái trống/thiếu số liệu nói rõ vì sao và chờ gì.
- **Hành động đặt cạnh dữ liệu.** Nút sửa nằm cạnh số liệu nó tác động; hành động toàn cục ở thanh
  trên; lệnh toàn cục khác nằm trong bảng lệnh `Ctrl K`.
- **Thông tin theo lớp.** Tổng quan tóm tắt → trang chặng có thẻ số và bảng → trang yêu cầu/sự
  kiện/theo vết xem chi tiết → trang cấu hình sửa thông số.
- **Điều hướng có lối đi tiếp.** Mỗi trang mở đầu bằng một dòng mô tả ngắn, có liên kết chéo tới
  chặng trước/sau hoặc trang liên quan; bảng trống hoặc bộ lọc không khớp luôn kèm biểu tượng, tiêu
  đề, lý do và nút/lối tắt tới việc cần làm (thêm nguồn, tạo nhóm, xóa bộ lọc, mở cấu hình). Thanh
  dưới có chú thích đích đến khi rê và giờ cập nhật số liệu.
- **Lần đầu có lộ trình, lỗi có lối thoát.** Khi thiết lập chưa xong, Tổng quan mở đầu bằng danh sách
  bốn bước có tiến độ sống (tạo nhóm → thêm proxy → kết nối 9Router → gửi yêu cầu đầu tiên), mỗi bước
  có nút tới đúng trang và bước gửi yêu cầu có địa chỉ base URL chép được. Đọc lỗi luôn là thẻ lỗi nêu
  việc cần làm kèm nút Thử lại và liên kết tới trang xử lý; thao tác nguy hiểm hỏi lại kèm danh sách
  hậu quả; thao tác an toàn có thể hoàn tác ngay trong toast.
- **Chuyển động có chủ đích.** Một thang chuyển động dùng chung trong `tokens.css`: đường cong
  `--ease-out` (vào nhanh, dừng êm), `--ease-drawer` cho ngăn kéo và tấm đáy, `--ease-spring` cho
  dấu tick; thời lượng `--dur-press` 110ms, `--dur-fast` 120ms, `--dur-exit` 140ms, `--dur-ui` 180ms,
  `--dur-page` 240ms, `--dur-slow` 280ms. Trang vào nhẹ (dịch lên 6px, mờ dần 240ms) và thẻ, thẻ chặng,
  biểu đồ, bước thiết lập lần lượt hiện lên theo nhịp 15ms; nút, tab, ô chọn trang, mục menu, hàng
  bảng và thẻ đều nhún khi bấm; thẻ chỉ nhấc 1px khi rê trên thiết bị có con trỏ chính xác; hộp thoại
  phóng nhẹ từ 0.97 khi mở và chơi hiệu ứng thoát ngắn hơn (140ms) trước khi rời DOM, tấm đáy điện
  thoại trượt từ cạnh dưới lên; menu, popover và toast dùng transition (không phải keyframes) để có
  thể bị ngắt giữa chừng, toast trượt vào từ dưới và mờ dần khi đi; tab có viên chỉ báo trượt theo
  tab đang chọn; biểu đồ vẽ nét lần đầu và khi bật/tắt chuỗi, sparkline mờ dần một lần; nút đang chạy
  thay biểu tượng bằng vòng xoay nhanh; nút Đọc lại xoay biểu tượng; bảng lệnh `Ctrl K` và bảng phím
  tắt mở tức thì (không hoạt ảnh) vì là thao tác bàn phím. `prefers-reduced-motion` thu toàn bộ thang
  thời lượng về 1ms, bỏ mọi độ trễ và tắt hoạt ảnh/chuyển cảnh (0.01ms), đồng thời JS đóng hộp thoại
  và ẩn toast ngay lập tức.

## Khả dụng và bàn phím

- **Điều hướng bằng bàn phím.** Liên kết "Tới nội dung chính" là điểm dừng Tab đầu tiên, hiện rõ khi
  được chọn và đưa con trỏ vào `#main`. Khung trang có đủ mốc `header` (thanh trên), `nav` (cây trang),
  `main`, `footer` (thanh dưới); mỗi trang một `h1`, mỗi khung là một `section` có tên trang; mọi nút
  chỉ có biểu tượng đều có `aria-label` (kể cả khi chữ trên thanh trên bị ẩn ở màn hẹp).
- **Vòng focus rõ ràng.** Mọi điều khiển dùng `:focus-visible` viền 2px màu `--focus`; ô nhập có thêm
  quầng xanh; dòng bảng, vùng biểu đồ và mục menu dùng viền lùi vào trong để không bị cắt. Cây trang
  thu gọn hoặc ngăn kéo đóng đặt `inert` nên liên kết ngoài màn hình không nhận focus; ngăn kéo mở
  giữ focus bên trong, đặt `inert` cho nội dung phía sau và trả focus về nút mở khi đóng bằng `Esc`.
- **Hộp thoại.** Dùng `<dialog>` gốc (chỉ một hộp thoại trong DOM tại một thời điểm), gắn
  `aria-labelledby` tới tiêu đề, `aria-describedby` tới câu hỏi ở hộp xác nhận; `Tab`/`Shift+Tab` lặp
  trong hộp thoại, `Esc` đóng (trừ khi đang gửi), focus trở về nút đã mở. Hộp xác nhận nguy hiểm đặt
  focus sẵn trên nút an toàn "Không".
- **Menu và bảng lệnh.** Menu Cấu hình, Giao diện và ô chọn trang theo mẫu menu button của WAI-ARIA
  APG: `↓` mở và vào mục đầu, `↑` mở ở mục cuối, `↑`/`↓`/`Home`/`End` di chuyển, `Esc` đóng và trả
  focus về nút mở. Bảng lệnh `Ctrl K` là combobox + listbox: `aria-activedescendant` trỏ mục đang
  chọn, `↑`/`↓` đổi mục, `Enter` mở, vùng `aria-live` đọc số kết quả; mở trang xong focus về `#main`.
  Popover Vấn đề nhận focus khi mở và trả focus về chuông khi `Esc`.
- **Bảng và tab.** Mỗi bảng có một điểm dừng Tab duy nhất (roving tabindex); `↑` `↓` `Home` `End`
  chuyển dòng, `Enter` mở dòng. Tiêu đề sắp xếp là nút bấm được bằng bàn phím và cập nhật `aria-sort`
  trên `th`; trạng thái trống là `role="status"`. Tab chế độ xem nhận `←` `→` `Home` `End`.
- **Thông báo sống và không chỉ dựa vào màu.** Toast đọc qua vùng `aria-live` lễ phép (lỗi dùng vùng
  khẳng định), dừng đếm khi rê hoặc focus vào và đóng bằng `Esc`. Dải sự cố, tóm tắt lỗi, thẻ lỗi và
  biểu mẫu dùng `role="alert"`; trạng thái lưu và JSON dùng `role="status"`. Viên trạng thái, nhãn và
  chấm nhóm luôn kèm chữ (chấm nhóm có thêm chữ ẩn cho trình đọc màn hình), bước thiết lập ban đầu có
  trạng thái ẩn "Đã xong / Đang làm / Chưa làm", chú giải biểu đồ và sơ đồ thác nước ghi tên chặng.
- **Biểu mẫu.** Trường bắt buộc có `aria-required`; gợi ý và lỗi nối bằng `aria-describedby`; lỗi đặt
  `aria-invalid` và `aria-errormessage`; tóm tắt lỗi là `role="alert"` với từng dòng là nút nhảy tới ô
  sai. `Ctrl S`, `/`, `Ctrl Enter` không chạy khi đang gõ trong ô nhập hoặc khi có hộp thoại mở.
- **Tương phản và chuyển động.** Chữ đạt WCAG 2.2 AA ở cả hai giao diện (kiểm tra tự động trong
  `browser_check.py`): `--muted` `#55657c` / `#8b9bb4`, `--faint` `#5b6b82` / `#7c8ca6`, `--error`
  `#c81e1e` / `#f87171`, nút chính dùng chuyển sắc đậm hơn `--grad-primary` (`#2563eb → #4f46e5`) để
  chữ trắng đạt 4.5:1, nền đỏ đậm `--error-strong` cho huy hiệu và toast lỗi. `prefers-reduced-motion`
  tắt mọi hoạt ảnh, hiệu ứng chuyển, độ trễ và cuộn mượt; hộp thoại, toast và bảng xương sống đóng
  ngay không chờ hiệu ứng thoát.

## Màu và chữ

| Vai trò | Sáng | Tối | Token |
| --- | --- | --- | --- |
| Nền canvas | `#f1f4f9` | `#0a0f1a` | `--bg` |
| Mặt phẳng thẻ | `#ffffff` | `#131c2e` | `--raised` |
| Mặt phẳng phụ | `#f8fafc` | `#0f1728` | `--panel` |
| Viền mảnh | `#e2e8f0` | `#24334f` | `--line` |
| Viền mạnh | `#cbd5e1` | `#364766` | `--line-strong` |
| Chữ chính | `#0f172a` | `#e8eef8` | `--ink` |
| Chữ phụ | `#334155` | `#c3cfdf` | `--ink-2` |
| Chữ mờ | `#55657c` | `#8b9bb4` | `--muted` |
| Chữ mờ nhạt | `#5b6b82` | `#7c8ca6` | `--faint` |
| Xanh chính | `#2563eb` | `#60a5fa` | `--blue` |
| Nền chọn | `#eff6ff` | `#142544` | `--blue-soft` |
| Chuyển sắc thương hiệu | `#3b82f6 → #6366f1` | `#3b82f6 → #818cf8` | `--grad` |
| Chuyển sắc nút chính | `#2563eb → #4f46e5` | `#2563eb → #4f46e5` | `--grad-primary` |
| Ổn định | `#047857` | `#34d399` | `--ok` |
| Cảnh báo | `#b45309` | `#fbbf24` | `--warn` |
| Lỗi | `#c81e1e` | `#f87171` | `--error` |
| Nền đỏ đậm (chữ trắng) | `#c81e1e` | `#dc2626` | `--error-strong` |

- Chữ giao diện: **Inter** (biến thiên 200–900, đã nhúng trong `apps/console/fonts` kèm bộ dấu tiếng
  Việt), 13px; nhỏ 12px; vi mô 11px; nhãn in hoa 11px; số dùng `font-variant-numeric: tabular-nums`
  toàn cục; `font-synthesis: none` để không bị giả đậm/nghiêng.
- Tên thương hiệu: **Source Serif 4** 650, 17px.
- Mã, địa chỉ, JSON: **Cascadia Mono** / Consolas (11.5px để x-height ngang chữ Inter 12px).
- Bán kính: ô nhập và nút 7px, thẻ 13px, hộp thoại 18px, viên trạng thái tròn 999px.
- Bóng: `--shadow-sm` cho thẻ, `--shadow-md` khi rê, `--shadow-lg` cho hộp thoại/menu, `--shadow-blue`
  cho nút chính và logo. Ở giao diện tối, `--shadow-sm`/`--shadow-md`/`--shadow-lg` kèm viền sáng mảnh
  `inset 0 1px 0` ở cạnh trên để mặt phẳng nổi rõ trên nền tối; ba lớp nền tối đi dần từ `--bg`
  (`#0a0f1a`) → `--panel` (`#0f1728`) → `--raised` (`#131c2e`).

### Thang chữ, dấu tiếng Việt và nhịp

- **Thang cỡ chữ** (`tokens.css`): `--micro` 10.5px (kbd, nhãn trục biểu đồ), `--tiny` 11px, `--small`
  12px, `--text` 13px, `--lead` 14px, `--title` 16px, `--headline` 20px, `--detail` 22px, `--metric`
  27px. Các cỡ lẻ cũ (10.5/11.5/12.5/13.5px) được gom về thang này; chỉ còn ngoại lệ có chủ đích:
  chữ ký thương hiệu 17px, tiêu đề trang 15px trong ô chọn trang, tiêu đề theo vết 18px, ô nhập điện
  thoại 16px (tránh trình duyệt tự phóng to) và chữ đơn cách 11.5px.
- **Chiều cao dòng cho dấu chồng**: `--lh-snug` 1.3 cho tiêu đề (h1–h3, tiêu đề thẻ, nhãn in hoa),
  `--lh-body` 1.5 cho chữ thân, `--lh-prose` 1.55 cho đoạn văn, ghi chú, mô tả và trạng thái trống,
  `--lh-tight` 1.2 cho số lớn; số liệu thẻ 1.1. Nhờ vậy các dấu chồng như Ấ, Ệ, Ố, ữ không bị cắt ở
  cỡ 11–13px. Tiêu đề và câu trạng thái trống dùng `text-wrap: balance`, đoạn văn dùng `text-wrap: pretty`.
- **Nhãn in hoa** (nhóm điều hướng, đầu menu, nhóm bảng lệnh, tên chặng, nhãn thống kê theo vết) dùng
  11px, giãn chữ 0.05–0.06em, line-height 1.3 để dấu tiếng Việt không dính nhau.
- **Số liệu**: số thẻ, số chặng, bảng, biểu đồ, viên trạng thái và thanh dưới đều dùng chữ số đều
  (`tabular-nums`), căn phải ở cột số; giá trị thẻ 27px đậm 650, giãn chữ −0.025em.
- **Nhịp khoảng cách**: thang 4px (`--space-1`…`--space-6`); lề trang `--pad` 16px (điện thoại 12px),
  khoảng cách giữa các khối trang 12px (`--gap`), đệm ngang thẻ/khung 16px, đầu thẻ và đầu biểu đồ
  cùng cao 42px, thanh khung 48px, ô điều khiển 32px, hàng bảng 34px (gọn: thấp hơn), hàng điều hướng
  26px, đầu nhóm điều hướng 24px.
- **Biểu tượng**: một bộ nét 24×24, `stroke-width` 1.75, đầu nét tròn, cỡ chẵn 12/14/16/18/20/22/26px;
  mũi tên gập, mũi tên quay lại, nút đóng hộp thoại và nút mở bảng số liệu đều là SVG cùng bộ thay vì
  ký tự văn bản. Chấm cuối sparkline nằm trong viewBox (2%–98%) nên không bị mép thẻ cắt.

## Thành phần

- **Nút**: cao 32px, nền trắng, viền `--button-line`, bo 7px, bóng nhẹ; nút chính nền chuyển sắc
  xanh–chàm chữ trắng; việc nguy hiểm chữ đỏ; nút biểu tượng vuông 32px; bấm nhún 0.97.
- **Ô nhập**: cao 32px, bo 7px, viền `--line-strong`; khi focus viền xanh và quầng 3px; ô số có nút
  ▲▼ ở mép phải (`lib/spin.js`), giữ Shift bước 10 lần.
- **Tab**: thanh phân đoạn nền `--panel` bo 9px; tab đang chọn có viên chỉ báo nền `--blue-soft`,
  viền `--blue-line`, bóng nhẹ trượt theo tab (180ms, `lib/tabs.js`), chữ xanh đậm, đậm 600.
- **Fieldset**: thẻ bo 13px, legend nằm trên viền, mô tả nhóm là dòng chữ nhỏ bên trong; đầu nhóm có
  đếm "n thay đổi" và nút "Hoàn tác nhóm" khi có mục đã sửa.
- **Biểu mẫu**: nhãn trái, điều khiển phải; trường bắt buộc có nhãn "Bắt buộc" và `aria-required`; gợi ý
  và ví dụ nằm dưới ô nhập, nối với ô bằng `aria-describedby`; lỗi hiện ngay dưới ô (`aria-invalid`).
  Kiểm tra khi rời ô và khi gửi; gửi lỗi thì hiện bảng tóm tắt lỗi ở đầu biểu mẫu (mỗi dòng là liên kết
  tới ô sai) và đưa con trỏ tới ô sai đầu tiên. Mỗi ô có dấu "Đã sửa" và nút "Đặt lại" riêng; thanh lưu
  dính đáy hiện "n mục đã sửa, chưa lưu", "Hoàn tác tất cả", "Bỏ qua" (hỏi lại nếu đang có thay đổi) và
  gợi ý `Ctrl S`. Rời trang khi còn thay đổi chưa lưu sẽ được trình duyệt hỏi lại.
- **Tóm tắt lỗi**: khung đỏ nhạt viền trái đỏ ở đầu biểu mẫu/cấu hình, tiêu đề "Có n … cần sửa", danh
  sách lỗi trùng chữ với lỗi cạnh ô; bấm một dòng để nhảy tới ô đó. Ở trang cấu hình khung này tự ẩn
  khi sửa xong.
- **Viên trạng thái**: capsule nền nhạt cùng tông, chấm màu phía trước, chữ đậm; `.pill-sub` là phần
  giá trị.
- **Nhãn trạng thái**: chip nhỏ bo 6px, chấm màu, nền và viền cùng tông.
- **Thẻ số**: thẻ trắng bo 13px; hàng tiêu đề có biểu tượng; số 27px đậm; thanh giới hạn 5px bo tròn
  (vai trò `progressbar` kèm giá trị đọc được); sparkline có vùng tô chuyển sắc, đường nền mảnh, chấm
  ở điểm cuối, ngắt tại chỗ trống và `aria-label`/`title` mô tả xu hướng (hiện tại, thấp nhất, cao nhất).
- **Khung (pane)**: thẻ trắng bo 13px, thanh tiêu đề 40px có liên kết/đạo cụ bên phải.
- **Mục gập**: nút tiêu đề có mũi tên xoay; nội dung là thẻ riêng (bảng nhãn–giá trị, sơ đồ pool,
  danh sách vấn đề).
- **Biểu đồ**: thẻ bo 13px; đầu thẻ có tiêu đề, giờ đang xem ("mới nhất" hoặc giờ rê) và chú giải dạng
  nút; đường 1.8px vẽ dần lần đầu và khi bật/tắt chuỗi (280ms), vùng tô mờ dần; vùng tô chuyển sắc
  22% → 0%; hộp đọc số nổi có đầu giờ + ngày và từng dòng chuỗi kèm đơn vị; chấm tròn khi rê; trục tung
  có đơn vị, lưới mảnh, vạch mốc thời gian; chân thẻ có tóm tắt chữ và bảng số liệu gập được.
- **Hộp thoại**: nền mờ làm nhòe phía sau, thẻ bo 18px, tiêu đề + nút ✕, nút hành động bên phải;
  mở bằng hiệu ứng phóng nhẹ từ 0.97 (180ms) và đóng bằng hiệu ứng thoát ngắn hơn (140ms) trước khi
  rời DOM; mở hộp thoại mới sẽ kết thúc ngay hộp thoại đang đóng để luôn chỉ có một `<dialog>`. Bấm ra
  ngoài để đóng khi không đang gửi. Hộp thoại nguy hiểm có biểu tượng cảnh báo đỏ cạnh tiêu đề.
  Lỗi khi gửi hiện trong khung đỏ có biểu tượng và câu nói rõ việc cần làm (ví dụ kiểm tra ứng dụng còn
  chạy không).
- **Xác nhận thao tác nguy hiểm**: câu hỏi ngắn, danh sách hậu quả cụ thể (`.confirm-details`) và dòng
  "Không thể hoàn tác thao tác này." khi thao tác không lấy lại được; nút xác nhận màu đỏ, nút hủy
  "Không" được chọn sẵn.
- **Toast**: thẻ nổi góc phải dưới, có biểu tượng, tự ẩn sau 4 giây (lỗi 9 giây); dừng đếm khi rê chuột,
  khi focus vào hoặc khi chuyển sang tab khác, và đếm tiếp khi quay lại.
  Toast của thao tác an toàn có nút "Hoàn tác" (xóa nguồn, tạm dừng nhận, dừng nhanh, tạm dừng nhóm,
  đổi cỡ pool, tải mặc định vào bản sửa) và giữ lâu hơn (8 giây).
- **Bảng lệnh (`Ctrl K`)**: hộp thoại giữa màn hình, tìm không dấu theo tên trang, mô tả, nhóm
  provider và lệnh; kết quả xếp theo đúng nhóm của thanh bên (Giám sát, Mục tiêu, Proxy, Chẩn đoán,
  Cấu hình & hệ thống) rồi tới Nhóm provider và Lệnh; nhớ 5 mục gần nhất; phím ↑↓ chọn, Enter mở,
  Esc đóng. Lệnh gồm ghi cấu hình, đọc lại số liệu, tạo nhóm, mở danh sách proxy, xem sự kiện lỗi,
  tạm dừng nhận, dừng nhanh, ẩn/hiện thanh bên, đổi giao diện, đổi mật độ bảng và xem phím tắt.
- **Bảng phím tắt (`?`)**: hai cột, liệt kê toàn bộ phím tắt.
- **Skeleton**: khung xương mờ khi chờ số liệu đầu tiên, có hình dạng giống trang sắp hiện — trang
  bảng có thanh công cụ và các dòng, trang số liệu có viên trạng thái, lưới thẻ và mục gập; `role="status"`
  đọc "Đang tải số liệu" và trang có `aria-busy` cho tới khi số liệu tới. Trang lỗi hiển thị thẻ báo lỗi
  kèm nút tải lại, về Tổng quan và xem sự kiện lỗi.
- **Trạng thái trống**: bảng trống hiển thị biểu tượng, tiêu đề, lý do (chưa có dữ liệu hay không khớp
  bộ lọc) kèm nút hành động kế tiếp; bảng lọc rỗng có nút "Xóa bộ lọc". Trang Yêu cầu và Relay đầu vào
  khi trống kèm địa chỉ base URL chép được; trang Cung cấp proxy và 9Router có lối tắt tạo nguồn/nhóm.
- **Thẻ lỗi đọc dữ liệu**: khi đọc thất bại, bảng hoặc khung hiện biểu tượng cảnh báo, tiêu đề nói cái
  gì không đọc được, thông báo lỗi gốc, nút "Thử lại" và liên kết tới trang xử lý (Sự kiện lỗi hoặc
  Ứng dụng và 9Router). Lỗi API nói rõ việc cần làm (kiểm tra ứng dụng còn chạy, tải lại trang khi lệch
  phiên bản, thử lại sau vài giây).
- **Danh sách thiết lập ban đầu**: thẻ "Thiết lập AnyDrip" trên Tổng quan khi thiết lập chưa xong, gồm
  thanh tiến độ "n / 4 bước" và bốn bước có trạng thái xong/đang làm/chờ: tạo nhóm provider, thêm nguồn
  hoặc nhập proxy, kết nối 9Router (đăng nhập nếu chưa), gửi yêu cầu đầu tiên (kèm base URL chép được).
  Bước đang làm được tô xanh; ẩn được bằng "Ẩn hướng dẫn" và mở lại từ liên kết "Hướng dẫn thiết lập"
  trên đầu trang; tự ẩn khi xong cả bốn bước.
- **Dải sự cố**: dải đỏ dưới hàng trạng thái nêu vấn đề đầu tiên, việc cần làm và nút "Xử lý ngay" mở
  thẳng trang liên quan (nhóm bị lỗi, cung cấp proxy, 9Router…), kèm "Sự kiện lỗi" và "Đọc lại".
- **Mất kết nối và kết nối lại**: dải trên cùng nêu thời điểm mất kết nối, số lần đã thử lại và nút
  "Thử lại ngay"; trang đang xem mờ nhẹ nhưng giữ nguyên bản sửa. Nếu mở console khi AnyDrip chưa chạy,
  thay nội dung trang bằng thẻ "Chưa kết nối được với AnyDrip" kèm nút "Thử lại ngay". Khi kết nối lại,
  toast "Đã kết nối lại với AnyDrip." xuất hiện và số liệu tự cập nhật.
- **Mật độ bảng**: nút trên thanh trên (và lệnh trong bảng lệnh) đổi giữa thoáng (mặc định) và gọn
  (dòng thấp hơn, đệm hẹp hơn); lưu trong `localStorage`.
- **Chip bộ lọc**: mọi bộ lọc đang áp dụng hiện thành chip có nút ×, kèm "Xóa tất cả" khi có bộ lọc;
  bỏ chip trả lại giá trị cho ô chọn hoặc ô tìm tương ứng.
- **Thanh thao tác hàng loạt**: khi chọn dòng ở Danh sách proxy, thanh công cụ được thay bằng thanh
  "Đã chọn n" với Kiểm tra, Cho phép, Chặn, Xóa và Bỏ chọn; bỏ chọn trả lại thanh công cụ.
- **Chân bảng**: phân trang ("1 đến 200 / 640", Trước, Sau) nằm dưới bảng, luôn nhìn thấy khi bảng cuộn.
- **Thanh dưới**: mỗi ô có `title` nói rõ số liệu và trang đích; ô đầu hiển thị giờ cập nhật gần nhất.

## Trang và tab

| Trang | Nội dung |
| --- | --- |
| Tổng quan | 5 viên trạng thái + câu sức khỏe, dải sự cố, danh sách thiết lập ban đầu (khi chưa xong), 6 thẻ số, 5 mục gập: đường đi của yêu cầu (4 thẻ chặng), nhóm provider, pool provider, vấn đề, proxy và tài nguyên |
| Biểu đồ | 5 biểu đồ, chọn khoảng 5/15/60 phút, tạm dừng, xuất CSV, nhãn Trực tiếp/Đã tạm dừng kèm giờ cập nhật, thanh tóm tắt khoảng, chú giải bật/tắt chuỗi, hộp đọc số theo con trỏ, bảng số liệu từng biểu đồ |
| Relay đầu vào / 9Router / Relay đầu ra / Cung cấp proxy | Tab Giám sát \| Cấu hình; thẻ số có biểu tượng; mục gập; bảng và pane bên cạnh |
| Yêu cầu | Viên trạng thái, tab Tất cả \| Đang chạy \| Lỗi \| Xong, tìm kiếm, bảng có nút Hủy, nút chép mã, sắp xếp theo cột; chọn dòng mở theo vết |
| Nhóm provider | Viên theo pha, tab Các nhóm \| Cấu hình chung, bảng nhóm; trang nhóm: viên trạng thái, 5 thẻ số, đề xuất cỡ pool, sơ đồ pool, bảng provider, bảng thay thế; form nhóm chia fieldset hai cột, gợi ý kèm ví dụ, kiểm tra khi rời ô, tóm tắt lỗi, dấu "Đã sửa" và "Đặt lại" từng ô, thanh lưu dính đáy, phần Nâng cao gập có đếm mục riêng |
| Phương án tối ưu | 4 thẻ số, khung đề xuất, máy tính tải mong muốn, bảng cỡ pool từng nhóm |
| Danh sách proxy | Viên Dùng được / Đang kiểm tra / Chờ cho phép / Chưa đạt, bộ lọc kèm chip, bảng proxy có nút chép địa chỉ, thanh thao tác hàng loạt thay thanh công cụ khi chọn, chân bảng phân trang |
| Nguồn proxy | Viên Đang bật / Đang tắt / Tải lỗi, đếm nguồn, bảng nguồn có nút Tải/Sửa/Xóa |
| Theo vết yêu cầu | Danh sách yêu cầu bên trái; bên phải là viên trạng thái, bảng nhãn–giá trị, dải tóm tắt (tổng thời gian, số bước, lỗi, đường găng, chú giải màu theo chặng), thác nước các bước tô màu theo chặng kèm cột Tỷ lệ, vạch lưới 25% và dấu ◆ đường găng, nút Chép thác nước, bảng sự kiện liên quan |
| Sự kiện | Viên theo mức, tab Mọi mức \| Lỗi \| Cảnh báo \| Thông tin, bộ lọc kèm chip và Xóa tất cả, bảng có nút chép mã yêu cầu, ô chi tiết; bảng chỉ giữ 200 dòng mới nhất trong DOM khi có sự kiện mới (vẫn giữ tới 2000 dòng trong bộ nhớ), "Tải thêm cũ hơn" hiện thêm các dòng cũ |
| Tất cả thông số | Fieldset hai cột, chip nhảy nhanh tới nhóm (kèm số mục đã sửa), ô số ▲▼, nút hiện mục nâng cao, tìm kiếm tô sáng từ khớp và đếm kết quả, tóm tắt lỗi, thanh lưu dính đáy kèm `Ctrl S` |
| Bộ giá trị và JSON | Hai khung: bộ giá trị đã lưu và ô JSON có nút lấy giá trị, mở tệp, tải về, định dạng, so sánh; dòng trạng thái JSON cho biết hợp lệ/số khóa/số thay đổi/lỗi theo dòng–cột; hộp so sánh có tóm tắt số thay đổi, giá trị sai và khóa lạ |
| Ứng dụng và 9Router | Viên AnyDrip / 9Router / đăng nhập, khung AnyDrip, khung 9Router có nút chạy/dừng/cập nhật, khung thông số liên quan; tab Giám sát \| Cấu hình |

## Hiệu năng và dọn dẹp

- **Thăm dò theo tab.** Khi tab bị ẩn, nhịp đọc số liệu của `store.js` và mọi vòng đọc của
  `lib/poll.js` (nhóm, sự kiện, proxy, nguồn, theo vết, runtime, 9Router) đều dừng hẳn; quay lại tab
  thì đọc ngay một lần rồi tiếp tục nhịp cũ. Đồng hồ toast cũng dừng khi tab ẩn.
- **Không rò rỉ khi đổi trang.** Bảng và thanh tab dùng chung một `ResizeObserver` (`lib/dom.js`);
  khi một trang rời DOM, `pruneResizeObservers()` gỡ mọi đích đã ngắt kết nối. Mỗi trang tự gỡ
  listener trong `destroy()` (phím tắt `/` của cấu hình, `Ctrl S` và `beforeunload` của form nhóm,
  `anydrip:theme` của trang hệ thống, các vòng đọc và `watchRequests`). Hộp thoại và bảng lệnh chỉ
  tồn tại khi mở.
- **Cập nhật tại chỗ.** Nhịp thăm dò mỗi giây chỉ vá số liệu đã đổi (so chữ ký) thay vì dựng lại nút
  thanh trên, thẻ chặng ở Tổng quan, dòng sức khỏe, bước thiết lập ban đầu, đề xuất và nút máy tính
  ở Phương án tối ưu; biểu đồ bỏ qua lần vẽ khi mẫu không đổi và không dựng lại hộp đọc số khi con
  trỏ vẫn trong cùng một mẫu.
- **DOM có trần.** Bảng Sự kiện chỉ dựng 200 dòng mới nhất khi có sự kiện mới; bảng proxy và yêu cầu
  phân trang 200 dòng; bộ biểu tượng chỉ còn các biểu tượng đang dùng.

## Phím tắt và trạng thái lưu

| Phím | Việc |
| --- | --- |
| `Ctrl K` / `Cmd K` | Mở bảng lệnh |
| `Ctrl S` / `Cmd S` | Xem và ghi thay đổi cấu hình; khi đang ở form nhóm thì lưu form nhóm |
| `/` | Đưa con trỏ vào ô tìm thông số ở trang cấu hình |
| `Ctrl Enter` | So sánh JSON đang dán ở trang Bộ giá trị và JSON |
| `Esc` | Xóa nhanh ô tìm thông số khi đang gõ |
| `[` | Ẩn hoặc hiện thanh bên |
| `?` | Mở bảng phím tắt |
| `Esc` | Đóng menu, hộp thoại |
| `↑` `↓` `Home` `End` `Enter` | Chuyển dòng, tới dòng đầu/cuối và mở dòng trong bảng |
| `←` `→` | Xem từng thời điểm trên biểu đồ |

`localStorage`: `anydrip.theme` (sáng/tối/hệ thống), `anydrip.density` (thoáng/gọn), `anydrip.sidebar`
(thu gọn hay mở), `anydrip.panes` (bố cục khung), `anydrip.tree.collapsed` (nhóm đang gập),
`anydrip.command.recent`, `anydrip.onboarding.dismissed` (đã ẩn danh sách thiết lập ban đầu).
Bản sửa cấu hình nằm trong `sessionStorage` (`anydrip.draft`).

## Kiểm tra trước khi báo xong

1. `python tests/console/browser_check.py` — mọi kiểm tra hành vi phải đạt, không lỗi console.
2. `python tests/console/screenshots.py <thư mục> normal` — không báo lỗi bố cục; xem lại ảnh các
   trang đã sửa ở cả 1366 và 1920, sáng và tối; kiểm tra thêm 1024, 820 và 390 nếu đổi bố cục.
   `browser_check.py` tự kiểm tra thêm: không cuộn ngang ở 320/390/768, mọi điều khiển ≥ 44px ở 390,
   bảng điện thoại có dòng nhắc vuốt và cột đầu dính, bảng lệnh toàn màn hình, hộp thoại dạng tấm đáy,
   biểu đồ cao ≥ 180px với nhãn trục đọc được, điện thoại xoay ngang không tràn, và phần `hygiene`:
   không còn `ResizeObserver`/listener sót lại sau khi đi qua mọi trang hai vòng, nhịp thăm dò dừng
   khi tab ẩn và chạy lại khi tab hiện, toast giữ nguyên khi tab ẩn, bảng Sự kiện có trần dòng, và
   nhịp thăm dò không dựng lại nút/thẻ/đề xuất khi số liệu không đổi.
3. `ctest --test-dir out/work-ui --output-on-failure` — kiểm tra C++ và gateway vẫn đạt.
4. Chạy gateway thật với `--ui apps/console` và chụp console thật khi thay đổi ảnh hưởng dữ liệu sống.
5. Nhớ build lại gateway sau khi thêm tệp mới trong `apps/console` (danh sách tài nguyên nhúng lúc build).
