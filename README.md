# AnyDrip

Gateway C++20 cho Windows x64, đứng giữa ứng dụng của bạn và 9Router. Bạn khai báo mục tiêu
(một nhóm provider); ứng dụng tự tìm, kiểm tra và gán proxy, đăng ký provider trong 9Router và giữ
nguyên trạng thái đó.

```text
client -> INPUT RELAY -> 9ROUTER -> OUTPUT RELAY -> proxy -> dịch vụ AI
          (gateway)                 (bridge + CONNECT)
```

Thiết kế hiện hành, gồm shape của fleet, admin API, monitor và trace: [contract.md](plans/261225-1343-goal-driven-rewrite/contract.md).
Ranh giới component, quyết định và giới hạn: [docs/architecture.md](docs/architecture.md).

## Mô hình

- **Mục tiêu là một nhóm provider** (`fleet`): tên, số provider, dịch vụ AI upstream, cách dùng
  proxy, danh tính ứng dụng, ghi đè phục hồi. Shape chính xác và việc đăng ký gì vào 9Router do
  [`fleet/model.hpp`](components/control/include/anydrip/control/fleet/model.hpp) và
  [`fleet/planner.cpp`](components/control/src/fleet/planner.cpp) quyết định.
  Thành viên do ứng dụng tạo, mỗi thành viên một mã ứng dụng, một mã máy và một proxy riêng.
  Đổi số lượng chỉ thêm hoặc bớt thành viên, các thành viên còn lại không bị đụng tới.
- **Proxy được cấp theo nhu cầu.** Nhu cầu = tổng proxy các nhóm cần + `proxy.reserve`. Khi thiếu,
  ứng dụng tải nguồn, kiểm tra và nhận proxy theo `proxy.admission`; khi đủ, nó chỉ giữ pool tươi.
  Proxy bạn chặn thì không bao giờ được dùng và không bao giờ tự đi trực tiếp nếu mode không phải
  `direct`.
- **Vòng điều phối** chạy quan sát → lập kế hoạch → ghi, lặp lại theo `fleet.reconcileSec` và khi có
  thay đổi. Nó không giữ trạng thái riêng ngoài SQLite nên khởi động lại vẫn tiếp tục đúng chỗ.
- **Mọi thông số nằm trong một schema**: [`config/settings.schema.json`](config/settings.schema.json)
  giữ khóa, mặc định, khoảng, đơn vị, nhãn, mô tả và các ràng buộc chéo. Schema được nhúng lúc build
  (`cmake/settings_schema.hpp.in`, `Settings::schema()`), nên tệp chạy không cần dữ liệu ngoài.
  Console vẽ cấu hình từ chính schema đó. Không có giá trị mặc định thứ hai trong mã.

### Dịch vụ AI từ chối provider

401, 403 và 429 là quyết định của dịch vụ AI về danh tính đang dùng, không phải provider hỏng. Chính sách
là một thiết lập, không phải hành vi cố định: `fleet.onRefusal` có hai chế độ. Chế độ thay (mặc định theo
hợp đồng) bỏ provider bị từ chối và tạo provider mới với danh tính và proxy riêng, phần còn lại của pool
vẫn phục vụ; chế độ chờ giữ nguyên provider đó (401/403 tới khi bạn thử lại, 429 hết hạn chờ). Trong chế
độ thay, chốt chặn vòng lặp mà contract gọi là `fleet.refusalStreakBeforeStop` dừng việc thay khi provider
vừa tạo cũng bị từ chối cùng lý do, và nhóm báo `auth` hoặc `rate_limit` để bạn xử lý.

Hai thiết lập này, giá trị mặc định và các lựa chọn của chúng: nhóm `fleet.recovery` trong
[`config/settings.schema.json`](config/settings.schema.json), và [contract.md](plans/261225-1343-goal-driven-rewrite/contract.md)
mục 3. Đừng chép giá trị vào đây. Hỏng vì lý do của chính provider (proxy chết, lỗi kết nối, timeout, 5xx
tới `fleet.replaceAfterFailures`) do `fleet.onFailure` quyết định, tách khỏi câu trả lời từ chối của dịch
vụ AI.

## Console

Giao diện web cục bộ do chính gateway phục vụ, không cần bước build riêng. Cây trang ở
[`apps/console/shell/tree.js`](apps/console/shell/tree.js), từng trang ở `apps/console/pages/`.

| Nhóm | Trang |
| --- | --- |
| Giám sát | `#overview` tổng quan theo chặng, `#input` relay đầu vào, `#router` 9Router, `#output` relay đầu ra, `#requests` yêu cầu đang xử lý |
| Mục tiêu | `#fleets` danh sách nhóm provider, `#fleets/<id>` chi tiết, `#fleets/new` tạo nhóm |
| Proxy | `#supply` cung cấp proxy, `#inventory` danh sách proxy, `#sources` nguồn proxy |
| Chẩn đoán | `#trace/<id>` theo vết một yêu cầu, `#events` sự kiện |
| Cấu hình | `#config/<area>` mọi thông số của một lĩnh vực, `#presets` bộ giá trị và JSON |
| Hệ thống | `#system` tiến trình, 9Router, cập nhật |

Số liệu ở ba chặng được đo riêng và không cộng lại: relay đầu vào đếm yêu cầu của client, 9Router
đếm từng lần gateway gửi sang, relay đầu ra đếm từng lần gọi qua proxy. Console gọi admin API
`POST /control` với header `X-AnyDrip: 1`; danh sách thao tác nằm ở
[`components/control/src/ops/table.cpp`](components/control/src/ops/table.cpp).

Bảng lệnh mở bằng `Ctrl K` để nhảy tới trang, nhóm provider hoặc chạy lệnh toàn cục; `Ctrl S` mở
bản xem lại thay đổi cấu hình, `[` ẩn/hiện thanh bên, `?` xem toàn bộ phím tắt. Hệ thống hình ảnh,
thành phần và quy ước giao diện nằm ở [docs/console-design.md](docs/console-design.md).

Mọi tệp trong `apps/console` được liệt kê lúc build (`console_assets.hpp`), nên thêm trang hoặc
tệp mới thì phải build lại gateway, kể cả khi đang chạy với `--ui`.

## Supervisor và bản portable

`apps/supervisor` (Node.js 24+) quản lý vòng đời: chọn cổng lần đầu, giữ session quản trị 9Router
trong bộ nhớ, khởi động lại tiến trình lỗi, kiểm tra và cài bản 9Router mới, và chuyển tiếp lệnh
`runtime` từ console. 9Router được chạy ở tiến trình riêng với `DATA_DIR` riêng; ứng dụng chỉ dùng
dashboard và API của nó, không ghi thẳng database. Bản phát hành khóa trong
[`config/release.json`](config/release.json) (0.6.5, xác minh SHA-512 trước khi giải nén).

`apps/launcher` là `AnyDrip.exe` của bản portable: đặt supervisor và các tiến trình con vào một
Windows Job Object để đóng app là dừng hết, không đụng tới 9Router khác trên máy.

## Build

Trên Windows cần MinGW-w64 (g++ 13), CMake 3.22+, Ninja, Python 3.11+, curl, tar và Node.js 24+
(phiên bản tối thiểu do `scripts/package.py` kiểm tra). Thư viện (asio, llhttp, SQLite, libcurl,
nlohmann/json) được tải theo phiên bản và checksum đã khóa, không cần trình quản lý gói.

```powershell
python scripts/deps.py
cmake -S . -B out/release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/release
ctest --test-dir out/release --output-on-failure
```

Sản phẩm: `out/release/anydrip.exe` (gateway), `out/release/launcher.exe` (`AnyDrip.exe` của bản
portable), các bài unit test. Thư mục build là tùy chọn; `python scripts/deps.py` luôn dùng
`out/deps`.

Chạy từ mã nguồn qua supervisor: `scripts/start.cmd` tự đặt `ANYDRIP_BIN` cho thư mục build của
nó. Nếu bạn build ở thư mục khác, gọi supervisor trực tiếp với biến đó:

```powershell
$env:ANYDRIP_BIN = (Resolve-Path out/release/anydrip.exe)
node apps/supervisor/start.mjs
```

Đóng gói bản portable, ghi `dist/AnyDrip` và `dist/AnyDrip-Windows-x64.zip`:

```powershell
python scripts/package.py out/release
```

Gói chứa `AnyDrip.exe`, `gateway.exe`, `node.exe`, `app/` (supervisor, console, config), release
9Router đã khóa và giấy phép. Không có `state/` hay dữ liệu cục bộ nào được đóng gói.

## Chạy

Bản portable: giải nén cả thư mục, mở `AnyDrip.exe`. Lần đầu app giải nén release 9Router nên có
thể mất vài chục giây. Console ở `http://127.0.0.1:20130`, hoặc cổng khác nếu lần chạy đầu phải
né cổng đang bận; đường dẫn thật được in ra khi khởi động. Trong **Hệ thống**, đặt mật khẩu quản
trị 9Router (8 ký tự trở lên) rồi đăng nhập. `AnyDrip.exe --headless` không mở trình duyệt.

Gateway chạy riêng, không qua supervisor:

```powershell
out/release/anydrip.exe --state state
out/release/anydrip.exe --help      # toàn bộ tham số
```

Mặc định: nhận yêu cầu ở `127.0.0.1:20128`, quản trị ở `127.0.0.1:20130`, 9Router ở
`http://127.0.0.1:20129`. Ứng dụng của bạn trỏ tới `http://127.0.0.1:20128/v1` và gọi model theo
tên mà nhóm provider đăng ký trong 9Router. `--port`, `--listen`, `--admin`, `--router`, `--prefix`, `--connections` ghi đè
đúng những khóa `system.*` tương ứng; `--state`, `--ui`, `--sources`, `--probe`, `--config` chỉ có
trên dòng lệnh. `--config` chỉ nạp giá trị vào thư mục state còn trống.

Biến môi trường:

| Biến | Ý nghĩa |
| --- | --- |
| `ANYDRIP_KEY_*` | Khóa API upstream. Nhóm provider tham chiếu **tên biến**, không lưu khóa; hậu tố `_{n}` cấp một khóa cho mỗi provider. Để trống tên biến nếu dịch vụ AI không cần khóa (ví dụ opencode.ai miễn phí) |
| `ANYDRIP_HOME` | Thư mục state của supervisor (mặc định `state/`) |
| `ANYDRIP_BIN` | Đường dẫn gateway cho supervisor |
| `ANYDRIP_HEADLESS` | Không mở trình duyệt |
| `ANYDRIP_ROUTER_COOKIE` | Cookie quản trị 9Router, khi chạy gateway ngoài supervisor |
| `ANYDRIP_MANAGER`, `ANYDRIP_SHUTDOWN` | Supervisor đặt cho gateway con; không cần đặt tay |

Trạng thái nằm trong thư mục state: `gateway.sqlite` (cấu hình, fleet, proxy, sự kiện),
`runtime.json` (cổng và tùy chọn tiến trình), `releases/` và `router/<id>/` (9Router và dữ liệu
của từng bản), `sources/` (danh sách proxy dạng `file:*.txt`). Đổi `ANYDRIP_HOME` để tách instance.

## Kiểm chứng

`ctest` chạy các bài đã đăng ký trong [`CMakeLists.txt`](CMakeLists.txt): kiểm tra ranh giới
component (`scripts/check_architecture.py`), kiểm tra schema và việc dùng khóa
(`scripts/check_settings.py`), unit test của settings, storage, control và gateway, cùng bốn bài
tích hợp trên loopback (gateway, providers, proxy relay, bridge/router).

Các bài cần mạng, bản 9Router thật hoặc trình duyệt không nằm trong `ctest`:

```powershell
python tests/integration/fleet_runtime.py out/release/anydrip.exe
python tests/integration/provider_runtime.py out/release/anydrip.exe --release state/releases/0.6.5
python tests/integration/managed.py               # thêm --update để cập nhật ảnh chụp kỳ vọng
node tests/console/fixture-server.mjs             # rồi: python tests/console/browser_check.py
python tests/lab/harness.py out/release/anydrip.exe tests/lab/scenarios/recovery.json --report out/run.json
node tests/load/load.mjs out/release/anydrip.exe --mode input --concurrency 100 --seconds 30 --report out/load.json
```

`fleet_runtime.py` và `provider_runtime.py` dùng release 0.6.5 đã cache trong `state/releases/0.6.5`
qua state tạm, không tải bản mới và không đọc database của bạn. Fixture là proxy loopback và một
origin cục bộ trả dữ liệu xác định: đây không phải bài thử nhà cung cấp thật, không đo hạn mức.

## An toàn

Chỉ dùng trên máy tin cậy. Admin API và console chỉ lắng nghe loopback và kiểm tra Host, Origin
cùng header riêng; chưa có đăng nhập nhiều người dùng. Tiến trình cục bộ có thể điều khiển ứng
dụng. Không mở cổng quản trị ra Internet và không chia sẻ thư mục state: bên trong có database
9Router, secret của relay và bản sao dữ liệu các lần nâng cấp.

Proxy chỉ điều khiển chặng relay đầu ra → dịch vụ AI. Chủ proxy nhìn thấy địa chỉ bạn kết nối, nên
chỉ dùng hạ tầng bạn được phép dùng. Địa chỉ dùng để thử proxy (`proxy.checkUrl`) nên do bạn kiểm
soát, không chứa secret; một lần thử đạt là GET trả 204 hoặc nội dung `anydrip-ok`. Chặng
gateway → 9Router mặc định đi trực tiếp: đừng đặt proxy công cộng ở đó vì nó thấy khóa 9Router và
prompt.
