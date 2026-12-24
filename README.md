# AnyDrip

Gateway C++20 cho 9Router trên Windows x64. Bản thử nghiệm chạy độc lập, gồm gateway, dashboard nội bộ, 9Router và Node.js trong cùng gói portable.

## Chạy bản portable

1. Giải nén toàn bộ `AnyDrip-Windows-x64.zip` vào thư mục có quyền ghi. Mở `AnyDrip.exe`. Lần đầu app giải nén release 9Router nên có thể mất vài chục giây. Giữ cửa sổ tiến trình đang chạy.
2. Mở đường dẫn quản trị in trong cửa sổ. Cổng mặc định là `http://127.0.0.1:20130`. Trong **9Router**, đặt mật khẩu riêng từ 8 ký tự rồi chọn **Thiết lập và kết nối**. Sau khi tắt hẳn app, kết nối lại bằng mật khẩu đó để sử dụng API quản trị. Session chỉ được giữ trong bộ nhớ tiến trình và cookie trình duyệt. Cookie của 9Router dùng chung host giữa các port. Dùng profile trình duyệt riêng khi chạy nhiều bản.
3. Trong dashboard 9Router, tạo API key cho harness và cấu hình provider. Sao chép Base URL từ **Tổng quan**. Mặc định là `http://127.0.0.1:20128/v1`. Chỉ áp dụng URL này khi gateway thực sự chiếm cổng đó.
4. Muốn chạy nền không mở trình duyệt, dùng `AnyDrip.exe --headless`. Đóng tab không dừng dịch vụ. Dùng Ctrl+C trong console khi muốn dừng. Đóng cưỡng bức sẽ đóng các tiến trình con thuộc app.

Lần đầu, trình khởi chạy ưu tiên gateway 20128, quản trị 20130, 9Router riêng 20129. Nếu 20128 bận, thường sẽ là 20129, 20130 và 20131 tương ứng. App không dừng dịch vụ khác. Các lần sau nó giữ cổng đã lưu. Nếu bị xung đột khi khởi động, sửa cổng trong `state/runtime.json` lúc app đã tắt.

**Chỉ dùng trên máy tin cậy.** API quản trị gateway chỉ lắng nghe loopback, kiểm tra Host, Origin và header riêng. App chưa có đăng nhập đa người dùng cho cổng quản trị. Các tiến trình cục bộ có thể điều khiển app. Tránh mở gateway ra Internet. Không chia sẻ thư mục state vì bên trong có database riêng của 9Router, session secret và bản sao dữ liệu các lần nâng cấp.

## Cấu hình

- **Cài đặt → Ứng dụng** quản lý địa chỉ, cổng, tiền tố đường dẫn ở upstream, số kết nối, URL thử proxy, tự khởi động, lịch cập nhật và phục hồi tiến trình. Lưu nhóm này khởi động lại gateway. 9Router chỉ cần khởi động lại khi đổi cổng nội bộ.
- **Gateway** quản lý giới hạn toàn cục, queue, thời gian chờ, backoff, retry budget, circuit breaker và buffer. **Proxy & lịch** quản lý thu thập, kiểm tra, cách ly và đồng bộ. Chu kỳ bằng 0 sẽ tắt từng tác vụ. Cấu hình hoạt động được ghi SQLite và có hiệu lực ngay. Deadline, mode và nhãn của request đã nhận giữ giá trị lúc vào.
- **Preset** có thể nhập bằng cách dán JSON, xuất file, cập nhật hoặc lưu bản sao với tên mới. **Giao diện** lưu theo trình duyệt. Dùng Ctrl+K để tìm nhanh.
- `config/defaults.json` chứa thông số khởi chạy ban đầu, `config/gateway.json` cấp giá trị lần đầu cho gateway. Sau đó app dùng `state/runtime.json` và `state/gateway.sqlite`. Đặt `ANYDRIP_HOME` để tách instance trước khi chạy. Khi nâng cấp chính AnyDrip, không ghi đè thư mục state.
- **JSON nâng cao** nhận một phần hoặc cả cấu hình. Ví dụ giới hạn nhóm và phân ưu tiên theo harness như sau.

```json
{
  "rules": {
    "harness:ide": {"active": 2},
    "provider:lab": {"rpm": 20},
    "model:local/example": {"gapMs": 300},
    "group:interactive": {"rps": 3}
  },
  "groups": {"lab": "interactive"},
  "aliases": {"local": "lab"},
  "priority": {"ide": 2}
}
```

Harness có thể gửi `X-AnyDrip-Harness: ide` và `X-AnyDrip-No-Retry: 1`. Các header điều khiển này được loại bỏ trước khi chuyển tiếp. Nhãn provider suy từ prefix model nên có thể khác provider cuối cùng sau fallback của 9Router. Không dùng nhãn do client khai báo làm ranh giới phân quyền.

## 9Router riêng và cập nhật

Gói cài đi kèm release khóa trong `config/release.json`. App xác minh SHA-512 trước khi giải nén. Nó dùng dashboard/API của release, không ghi thẳng database 9Router. Trong **Cài đặt → Ứng dụng**, chọn **Kiểm tra phiên bản** rồi **Cập nhật** khi có bản mới. Kiểm tra định kỳ mặc định 24 giờ. Tự cài mặc định tắt.

Trước khi đổi bản, app tải và kiểm tra gói, xả queue, dừng tiến trình riêng, sao chép thư mục dữ liệu vào vị trí mới và kiểm tra API cùng dashboard. Chỉ sau đó mới ghi manifest. Khởi động lỗi sẽ thử chạy lại bản trước. **Quay về** dùng lại cả dữ liệu ở thời điểm trước nâng cấp. Không tự gộp dữ liệu phát sinh sau khi nâng cấp. Các bản cũ tiếp tục chiếm dung lượng để phục hồi.

## Proxy và provider

- Thêm nguồn URL không chứa thông tin đăng nhập hoặc `file:list.txt` đặt trực tiếp trong `state/sources`. Mỗi dòng là IPv4:port, tùy chọn prefix http, https, socks4 hoặc socks5. URL nguồn chỉ dùng để lấy danh sách. Nút **Thu thập** không tự bật scanner. Import thủ công cho phép địa chỉ nội bộ, chỉ nhập hạ tầng được cấp phép.
- Đặt URL probe do bạn kiểm soát, không có secret, query hay dữ liệu nhạy cảm. GET qua proxy phải trả 204 hoặc nội dung `anydrip-ok`. Không dùng tài khoản, model hay prompt thật với proxy công cộng. Endpoint thử phải phù hợp với chính sách mạng và hỗ trợ lưu lượng kiểm thử.
- Dùng **check**, **trust** rồi **approve** chỉ với hạ tầng tin cậy được phép sử dụng. **Đối chiếu** xem diff trước khi đồng bộ. Các slot `anydrip/1`, `anydrip/2`… dành riêng cho ứng dụng. Slot dư bị tắt để bảo toàn ID. Dùng dashboard 9Router để xóa hẳn slot đã gỡ liên kết nếu cần. Khi bật đồng bộ định kỳ, chỉ các endpoint đủ điều kiện và còn hạn mới được chọn. Hãy bật lịch kiểm tra ngắn hơn thời hạn hiệu lực.
- **Provider & route** cho phép truy vấn, thao tác bằng lệnh JSON, lưu template và chạy nhiều lệnh theo thứ tự. Batch trả kết quả riêng từng lệnh, không phải transaction chung. Với provider mới, tham chiếu tên biến môi trường `ANYDRIP_KEY_...` bằng trường `keyEnv`. Đặt biến trước khi khởi động. OAuth và các trường đặc thù có thể cấu hình trực tiếp trong tab 9Router.

```json
{"resource":"providers","method":"POST","body":{"provider":"openai","name":"Lab","keyEnv":"ANYDRIP_KEY_LAB"}}
```

## Build và kiểm tra

Trên Windows cần MinGW-w64, CMake 3.22+, Ninja, Python 3.11+, curl, tar và Node.js 24+. Các lệnh sau chạy từ repo.

```powershell
python scripts/deps.py
cmake -S . -B out/build -G Ninja
cmake --build out/build
ctest --test-dir out/build --output-on-failure
python scripts/package.py
python tests/integration/managed.py
python tests/integration/managed.py --update
python tests/lab/harness.py out/build/anydrip.exe tests/lab/scenarios/recovery.json --report out/build/run.json
python tests/lab/harness.py out/build/anydrip.exe tests/lab/scenarios/recovery.json --report out/build/next.json --compare out/build/run.json
```

Bản portable ở `dist/AnyDrip`. Chỉ các file được chỉ định mới được đóng gói. Test cập nhật cần mạng để lấy bản 0.6.3 và release mới nhất từ npm. Test provider dùng mock loopback. Chạy gateway riêng với 9Router có sẵn bằng `out/build/anydrip.exe --port 20129 --router http://127.0.0.1:20128 --admin 20130 --state out/build/external`. Trong chế độ đó có thể truyền cookie quản trị hợp lệ bằng `ANYDRIP_ROUTER_COOKIE`. Không dùng chung state với bản managed.

Đọc thêm [kiến trúc, nguồn tham chiếu và giới hạn](docs/architecture.md).
