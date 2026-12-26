# Kiến trúc AnyDrip

Mã nguồn là nguồn sự thật về hành vi. Tài liệu này chỉ ghi điều mã không nói được: ranh giới,
lý do chọn, và nơi cần đọc. Mọi con số mặc định nằm trong
[`config/settings.schema.json`](../config/settings.schema.json); đừng chép lại ở đây.

## Ranh giới tiến trình

```text
AnyDrip.exe            launcher, giữ mọi tiến trình con trong một Job Object
  node app/supervisor  chọn cổng, giữ session 9Router, khởi động lại, cập nhật release
    9router             release 0.6.5 nguyên bản, DATA_DIR riêng
    gateway.exe         anydrip.exe: relay đầu vào, relay đầu ra, control plane, console
```

- `apps/launcher` không tìm hay dừng tiến trình theo cổng; nó chỉ sở hữu hai tiến trình con của mình.
  Vì vậy một bản 9Router khác trên máy không bị ảnh hưởng.
- `apps/supervisor` là tiến trình cha duy nhất biết về release, cổng và mật khẩu quản trị. Nó chuyển
  tiếp lệnh `runtime` của console sang gateway, và chuyển thay đổi `system.*` / `router.apiTimeoutMs`
  ngược lại cho supervisor (`components/control/src/ops/settings.cpp`).
- Gateway là một tiến trình C++ duy nhất với hai listener: listener nhận yêu cầu và listener quản trị
  (+ console). Listener quản trị luôn bind `127.0.0.1` (`apps/gateway/main.cpp`).

## Ranh giới component

Thứ tự phụ thuộc là thứ tự trong `DEPENDENCIES` của
[`scripts/check_architecture.py`](../scripts/check_architecture.py). Script chạy trong `ctest` và
thất bại khi một component include component không nằm trong tập cho phép, include file `.cpp`,
include header không tồn tại, hoặc dùng `using namespace std` trong header công khai.

```text
core           -> (không phụ thuộc component nào)   settings, kiểu cơ bản, số liệu tiến trình
network        -> core                              HTTP server/client, transport libcurl, trace, CONNECT relay
storage        -> core                              SQLite: khóa/giá trị, event log có chỉ mục
gateway        -> core, network                     relay đầu vào, relay đầu ra, giám sát phản hồi, series
integrations   -> core, network                     9Router: đọc, node/connection, redaction
proxy          -> core, network, storage            kho proxy: nguồn, kiểm tra, trạng thái, cấp theo nhu cầu
control        -> core, network, storage, gateway, integrations, proxy
                                                    admin API, bridge, reconciler, monitor, migration
```

Quy tắc đằng sau thứ tự này: một component chỉ được gọi xuống, không được gọi lên. `gateway` không
biết gì về proxy hay fleet; nó chỉ nhận một `OutputTarget` đã xác thực và chuyển tiếp đúng một lần
(`components/gateway/include/anydrip/gateway/output_target.hpp`). `control` là nơi duy nhất ghép ba
thứ lại: quyết định ai được gọi, qua proxy nào, và ghi kết quả vào trạng thái fleet. `proxy` không
biết fleet tồn tại; nó nhận `setNeed(int)` và trả về `views()`.

`gateway` không sở hữu luồng IO. `Admin` (control) sở hữu control thread, một worker cho lệnh đọc
chậm (`views`) và một worker tuần tự cho các lần gọi 9Router (`remote`, trong `reconciler.hpp`).
Một luật duy nhất giữ cho ranh giới này an toàn: việc ghi SQLite không bao giờ chạy trên IO thread —
một ổ đĩa đầy hay database bận sẽ làm hỏng cả tiến trình (`components/control/src/admin.cpp`).

## Đường đi của một yêu cầu

```text
client -> INPUT RELAY -> 9ROUTER -> OUTPUT RELAY -> proxy -> dịch vụ AI
```

1. **Input relay** (`components/gateway/src/input/`) nhận HTTP/1.1, xếp hàng theo
   `input.maxActive`/hàng đợi/giới hạn theo nhãn, gắn header trace, gửi sang 9Router và kiểm tra phản
   hồi. Retry ở đây chỉ là gateway → 9Router; 9Router có retry nội bộ riêng.
2. **9Router** chọn provider theo cấu hình của chính nó rồi gọi lại URL của connection; ứng dụng ghi
   URL đó trỏ về bridge loopback khi tạo connection (`components/control/src/fleet/planner.cpp`).
3. **Bridge** (`components/control/src/bridge.cpp`) xác thực Basic credential của relay, kiểm tra
   khóa upstream qua tên biến, chọn proxy còn đủ điều kiện, rồi giao cho output relay.
4. **Output relay** (`components/gateway/src/output/`) chuyển tiếp đúng một lần qua proxy, stream
   phản hồi về, không retry, không đổi tuyến, không đổi danh tính.

Header do client gửi lên và `X-AnyDrip-*` bị loại bỏ trước khi sang 9Router
(`components/gateway/src/input/attempt.cpp`). Danh tính provider là header ứng dụng do chính ứng dụng
sinh và gửi ở chặng bridge; nó không giả lập trình duyệt, hệ điều hành hay TLS fingerprint.

## Nhóm provider là mục tiêu

`Fleet` (`components/control/include/anydrip/control/fleet/model.hpp`) là thứ người dùng khai báo.
`FleetState` (`components/control/include/anydrip/control/fleet/state.hpp`) là thứ ứng dụng đang giữ:
thành viên, proxy đã gán, sức khỏe, lịch sử thay thế. Ba tệp trong `components/control/src/fleet/` tách
ba câu hỏi khác nhau:

- `planner.cpp` là hàm thuần: từ trạng thái đã quan sát, tính ra các thao tác cần ghi vào 9Router.
  Không I/O, nên test được không cần router.
- `replacement.cpp` quyết định thành viên nào hỏng và hỏng vì đâu (`proxy`, `errors`, `resource`).
- `binding.cpp` quyết định proxy nào thuộc về thành viên nào.

`remote.cpp` thực thi kế hoạch, `reconciler.cpp` là vòng lặp và `status.cpp` biến sự thật thành một
pha và một lý do người vận hành đọc được.

### Chính sách từ chối

401/403/429 là câu trả lời của dịch vụ AI về danh tính đang dùng, không phải hỏng đường ra. Hành vi do một
thiết lập quyết định, không cố định trong mã:

- `fleet.onRefusal` có hai chế độ: thay provider bị từ chối bằng provider mới (danh tính và proxy riêng,
  phần còn lại của pool vẫn phục vụ), hoặc giữ provider đó và chờ (401/403 tới khi bạn thử lại, 429 hết
  hạn chờ). Hợp đồng chọn chế độ thay làm mặc định; giá trị đang dùng đọc từ schema.
- Chốt chặn vòng lặp mà contract gọi là `fleet.refusalStreakBeforeStop` chỉ có tác dụng trong chế độ thay:
  bị từ chối lặp lại cùng lý do trên provider vừa tạo thì nhóm dừng thay, báo `auth` hoặc `rate_limit`, và
  để việc xử lý cho người vận hành.
- Một câu trả lời từ chối không bao giờ bị tính là lỗi của proxy hay của đường kết nối, và không bao giờ
  làm đổi proxy hay danh tính của chính thành viên đang bị từ chối; kết quả muộn (5xx tới sau khi đã 429)
  không xóa nguyên nhân hay rút ngắn hạn chờ (`fleet/health.cpp`).

### Bất biến: hỏng cả nhóm thì chờ, không thay

Khi mọi thành viên cùng hỏng trong một cửa sổ, nguyên nhân nhiều khả năng là dịch vụ AI hoặc địa chỉ
dùng để kiểm tra proxy, không phải từng proxy. `replaceMembers` gắn `upstreamDown` cho tất cả và
không tạo provider thay thế; `checkAddressNeeded` yêu cầu một lần gọi trực tiếp tới `proxy.checkUrl`
(`components/control/src/reachability.cpp`) trước khi kết luận proxy chết. Chỉ khi địa chỉ đó trả lời
được mới có thay thế.

## Proxy: nhu cầu dẫn dắt

`Supply` (`components/proxy/src/supply.cpp`) nhận `setNeed()` từ reconciler, cộng `proxy.reserve`, và
chỉ tải/kiểm tra khi còn thiếu. Khi đủ, nó chỉ giữ pool tươi. Trạng thái proxy là một máy trạng thái
thuần (`components/proxy/include/anydrip/proxy/state.hpp`), không I/O.

Chính sách nhận proxy là `proxy.admission`; mặc định chỉ nhận proxy đến từ nguồn có `trusted: true`.
Proxy người dùng chặn thắng mọi chính sách. Proxy nhập tay được coi là đã cho phép nhưng vẫn phải
đạt kiểm tra. Một lần kiểm tra đạt là GET trả 204 hoặc nội dung `anydrip-ok`
(`components/proxy/src/checks.cpp`): đây là hợp đồng với địa chỉ thử, không phải phép đo chất lượng.

Địa chỉ loopback, private và reserved bị loại khỏi danh sách tải về (`components/proxy/src/endpoint.cpp`).
Ngoại lệ duy nhất là nguồn `trusted: true` có host là IP loopback, dùng cho bài thử cục bộ.

## Relay CONNECT

`network::ProxyRelay` là listener loopback nhận CONNECT đã xác thực và mở tunnel qua proxy mà control
plane đã cấp (`RouteLease`). Tunnel chạy trên socket thuần, không đi qua curl. Vì vậy nó chỉ chuyển
byte opaque: không thấy HTTP status, token hay thời gian model, và không can thiệp TLS.

Relay yêu cầu libcurl có async DNS resolver; thiếu thì nó đóng trước khi DNS/dial và báo
`unavailableReason` trong stats, thay vì chặn luồng IO hay âm thầm đi trực tiếp
(`components/network/src/tunnel/relay.cpp`).

Số đo của CONNECT không cộng vào số đo HTTP: một tunnel là một phiên, không phải một request.

## Cấu hình

`Settings` là bất biến và dùng chung qua `std::shared_ptr<const Settings>`. Thay đổi tạo ra một
instance mới đã kiểm tra, rồi được phát cho các thành phần đang chạy. Không có giá trị mặc định thứ
hai trong mã: khóa lạ ném `SettingsError`, không có fallback tại chỗ gọi.

Mỗi component đọc một struct nhỏ đúng một lần mỗi lần cấu hình (`InputConfig`, `OutputConfig`,
`SupplyConfig`, `TunnelConfig`, `ReconcilerConfig`, `FleetDefaults`). Nhờ vậy một thay đổi cấu hình
không cần khởi động lại, trừ những khóa mà schema đánh dấu `restart` (cổng, địa chỉ).

Giá trị cũ được chuyển khi nạp, và một sự kiện `settings_migrated` ghi lại từng khóa đã đổi. Một giá
trị bằng đúng mặc định cũ nhường chỗ cho mặc định mới; người đã cố ý chọn giá trị cũ phải đặt lại
(`components/storage/src/settings_store.cpp`).

`scripts/check_settings.py` giữ schema và mã khớp nhau: mỗi khóa phải được đọc ở đâu đó, mỗi khóa
được đọc phải có trong schema, và các ràng buộc chéo phải thỏa với chính giá trị mặc định.

## Trạng thái và sự kiện

Một tệp SQLite trong thư mục state (`components/storage/`): bảng khóa/giá trị cho cấu hình, fleet,
proxy và nguồn; bảng `events` có chỉ mục theo chặng (`level`, `area`, `trace`, `fleet`, `provider`,
`proxy`) và thời hạn lưu theo schema.

Sự kiện chỉ ghi mã lỗi và trường đã lọc, không ghi body hay credential: lỗi đi qua `safeError`
(`components/gateway/src/codes.cpp`) trước khi vào event hay span. Bản đọc từ 9Router được làm sạch
bằng `clean()` (`components/integrations/src/redaction.cpp`) vì phản hồi quản trị có thể chứa khóa.
Trace id là id của yêu cầu ở đầu vào và được gửi sang 9Router; nếu 9Router đánh rơi header thì phía
đầu ra chỉ được ghép khi có đúng một ứng viên, và ghi `match: "inferred"`. Không đoán.

Ứng dụng chỉ dùng dashboard và API `/api/...` của 9Router (`components/integrations/src/router.cpp`),
không đọc hay sửa database của nó. Nhờ vậy nâng cấp 9Router không cần biết về AnyDrip.

## Console

`apps/console` là ES module thuần, không bước build. Điểm vào `app.js` chọn trang theo hash; mỗi
trang export `mount(context)`. Cấu hình được vẽ từ schema, nên thêm một khóa không cần sửa console.

Ràng buộc có chủ đích: mỗi trang phải dùng được ở 1366×768 mà không cuộn ngang; số liệu ở ba chặng
được trình bày riêng, không có ô "tổng"; số chưa có mẫu hiển thị là chưa có, không phải 0.

Danh sách tệp console được nhúng lúc build (`console_assets.hpp`), nên thêm tệp mới cần build lại
gateway — kể cả khi chạy với `--ui`.

## Kiểm chứng

| Bài | Chứng minh điều gì |
| --- | --- |
| `architecture` | Không có include vượt ranh giới component (`scripts/check_architecture.py`) |
| `settings_usage` | Schema và mã đọc khóa khớp nhau (`scripts/check_settings.py`) |
| `settings`, `storage`, `control`, `unit` | Logic thuần: cấu hình, migration, máy trạng thái, plan |
| `integration` | Gateway với máy chủ loopback, gồm cả khởi động lại |
| `providers` | Vòng đời provider và fleet trên 9Router giả lập loopback |
| `proxy_relay` | CONNECT relay với proxy và TLS cục bộ |

`tests/integration/managed.py`, `provider_runtime.py` và `fleet_runtime.py` cần bản 9Router thật đã cache
hoặc trình duyệt, nên không nằm trong `ctest`; README nêu lệnh. Kết quả của chúng là bằng chứng tại thời
điểm chạy, không phải bảo đảm thường trực, và không chứng minh tương thích với mọi dịch vụ AI.

## Giới hạn đã biết

Các mục dưới đây là hành vi hiện tại, không phải mong muốn:

- `tests/integration/managed.py` vẫn đi theo đường packaging cũ (`dist/AnyDrip/AnyDrip.exe`); chưa
  được chuyển sang mô hình fleet.
- Proxy pool `anydrip/N` trong 9Router không còn được đồng bộ; migration báo chúng trong `problems`.
- p95 theo từng provider luôn là `null` trong `fleets` status (`fleet/status.cpp`): chưa có nguồn đo, nên
  console không hiển thị số thay thế.
- Chưa có đăng nhập nhiều người dùng cho cổng quản trị và chưa có cách ly TLS cho proxy.
