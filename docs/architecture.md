# Kiến trúc AnyDrip

## Ranh giới tiến trình

- `apps/launcher` là launcher Windows. Job Object giới hạn vòng đời các tiến trình con của bản portable. Dashboard dùng trình duyệt, đóng tab vẫn tiếp tục xử lý request.
- `apps/supervisor` quản lý bản phát hành, chọn cổng lần đầu, giữ session quản trị trong bộ nhớ, khởi động và phục hồi các tiến trình. Node.js đi kèm phục vụ cả supervisor và 9Router.
- `apps/gateway/main.cpp` lắp các module của gateway C++20. `network` xử lý HTTP, `gateway` quyết định lịch gửi và kiểm tra phản hồi, `control` cung cấp API cục bộ và quản lý pool. Các tác vụ nền tách khỏi luồng chuyển tiếp.
- `components/core` quản lý cấu hình và số liệu. `storage` giữ trạng thái của AnyDrip trong SQLite. `components/integrations/include/anydrip/integrations/router.hpp` là điểm tích hợp API 9Router. `apps/console` chứa UI, logo, font và mô tả thao tác.
- `config` giữ mặc định và phiên bản đã khóa. `scripts` chuẩn bị thư viện và đóng gói theo danh sách file cho phép. Các sản phẩm build nằm trong `out` và `dist`. Dữ liệu phiên làm việc phải ở ngoài mã nguồn và gói phân phối.


## Component và phụ thuộc

Mỗi component C++ có target CMake riêng, header công khai trong `include/anydrip/<component>` và phần triển khai trong `src`. Mã ứng dụng chỉ lắp ghép và điều khiển vòng đời. `Admin` sở hữu `Pool` qua composition. Gateway ẩn trạng thái hàng đợi và cung cấp các thao tác điều khiển qua phương thức công khai.

```text
apps/
  gateway/                 executable C++ và vòng đời ứng dụng
  launcher/                launcher Windows, icon và tài nguyên
  supervisor/              quản lý tiến trình và release 9Router
  console/
    components/            DOM, bảng, card, form và dialog dùng chung
    features/              overview, pool, sources, routing, logs, router, settings
    services/              giao tiếp API quản trị
components/
  core/                    kiểu dữ liệu, cấu hình và số liệu tiến trình
  network/                 HTTP server và HTTP client
  storage/                 SQLite và sự kiện bền vững
  gateway/                 request, lịch gửi, giới hạn và response guard
  integrations/            API và đồng bộ 9Router
  proxy/                   pool, thu thập, probe và lệnh quản lý
  control/                 HTTP quản trị, provider và điều phối tác vụ
cmake/                     phụ thuộc và header sinh lúc build
config/                    mặc định và release đã khóa
scripts/                   chuẩn bị, kiểm tra kiến trúc và đóng gói
tests/                     unit, integration và lab cục bộ
```

Chiều phụ thuộc được khai báo bằng target CMake. Core nằm dưới network và storage. Gateway dùng network. Integrations dùng network. Proxy dùng storage và integrations. Control lắp gateway và proxy. Các component phía dưới không được include control hoặc mã ứng dụng. Header không chứa triển khai nghiệp vụ. `ui.js` là điểm export các component dùng chung, các màn hình và thao tác nằm trong từng thư mục feature. Có thể bổ sung màn hình hoặc adapter mà không sửa cách vẽ bảng, form hay dialog.

## Các quyết định sau khi đọc mã cũ

Đối chiếu mã Python trong `proxy-pool-manager _binh (2).rar` có SHA-256 `723C9A7CFE7FCD9DDA4CE0C538A43A0CF03269F195AE3CC508D4552E8881F8F3`.

| Điểm tham chiếu | Quyết định |
| --- | --- |
| NewScanner lưu danh sách, vị trí quét, endpoint lỗi và thống kê nguồn trong scan_state.json | Lưu trạng thái pool theo endpoint, tách thu thập khỏi probe. Endpoint mới cần được kiểm tra và phê duyệt. |
| PoolRotator và cơ chế bổ sung từ danh sách dự phòng | Duy trì mục tiêu số slot, thời hạn health, cách ly và tái kiểm tra. Chỉ đồng bộ hạ tầng đã duyệt. |
| _auto_adjust_preset dùng các mốc 5, 15, 35 để điều chỉnh theo lượng dự phòng | Hiển thị áp lực pool, tách preset và các chu kỳ tự động. Người vận hành chủ động áp dụng preset. |
| LogMonitor ghép log console với thời điểm request gần nhất | Ghép sự kiện theo ID request và lần thử ngay tại gateway để tránh gán nhầm khi chạy đồng thời. 429 được xử lý theo hạn mức và Retry-After, không kích hoạt đổi proxy. |
| ssh_scan.py chạy kiểm tra từ xa qua SSH và nhận JSONL | Chưa tích hợp runner từ xa. Probe hiện chạy cục bộ, chỉ dùng endpoint thử riêng và dữ liệu vô hại. |

## Adapter 9Router

Đã đọc checkout 9Router 0.5.75 tại commit `560bed385a4e12cf059505f26d5854cbdd7f2f00` có thay đổi cục bộ và đối chiếu với gói phát hành 0.6.5. Xem [mã upstream](https://github.com/decolua/9router). Bản portable giải nén release riêng, dùng DATA_DIR riêng và giữ nguyên checkout của người dùng. Dữ liệu provider, combo, alias và setting do 9Router quản lý qua API và dashboard của chính release. Việc chuyển đổi định dạng model, phiên và tool do 9Router thực hiện. Không sửa trực tiếp bảng SQLite hoặc cache của 9Router.

Đối chiếu pool theo tên slot dành riêng. Giữ ID khi cập nhật, vô hiệu hóa slot dư. Nếu một chuỗi ghi lỗi, adapter thử hoàn tác các thay đổi đã biết. Khi kết nối mất ngay sau lệnh ghi, đọc lại diff trước khi tiếp tục. API từ xa không đảm bảo giao dịch nhiều tài nguyên. Khi nâng cấp, thử release trên bản sao dữ liệu, kiểm tra tiến trình và chỉ đổi manifest sau khi thành công. Rollback quay lại cả phiên bản và dữ liệu cũ.

## Vòng đời request và giới hạn

Gateway nhận HTTP/1.1 và giữ body request trong giới hạn 16 MiB. Không hỗ trợ WebSocket hoặc HTTP/2 trực tiếp. Các giới hạn toàn cục và theo nhãn cùng có hiệu lực. Thời gian chờ queue, deadline và số lần thử đều hữu hạn. Bộ đếm tại dashboard đo ở gateway, không phản ánh chắc chắn provider sau fallback. Lịch sử biểu đồ được lấy mẫu khi mở tab.

Passthrough ưu tiên trả sớm. Initial Buffer cho phép kiểm tra phần đầu. Full Buffer đánh đổi thời gian nhận byte đầu để kiểm tra toàn bộ. Adaptive chọn cách xử lý tùy response. Khi đã gửi một phần cho harness, lỗi tiếp theo kết thúc stream và được ghi nhận, không phát lại. Tham chiếu [định dạng SSE](https://html.spec.whatwg.org/multipage/server-sent-events.html) và [tính lặp an toàn của HTTP](https://www.rfc-editor.org/rfc/rfc9110.html#section-9.2.2). Upstream có thể đã xử lý request trước khi ngắt kết nối. Với thao tác có tác dụng phụ, dùng X-AnyDrip-No-Retry.

## Kiểm chứng

- `tests/unit` kiểm tra logic lõi. `tests/integration/gateway.py` chạy gateway với máy chủ kiểm thử trên loopback.
- `tests/integration/managed.py` khởi chạy bản portable trong thư mục state tạm, dùng 9Router thật với upstream thử cục bộ và kiểm tra quản trị, đổi cổng, đồng bộ và vòng đời tiến trình.
- `tests/lab` chạy và so sánh kịch bản bằng CLI. Chưa có trình biên tập Test Lab trực quan hay mô phỏng đầy đủ tài khoản, thiết bị và mạng. Các bài thử không chứng nhận tương thích với mọi nhà cung cấp hoặc mọi loại SSE. Không gửi danh tính giả đến dịch vụ thật.
