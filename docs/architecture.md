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
    features/              overview (ingress/egress), pool, sources, routing, logs, router, settings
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

Console dùng các tab theo công việc, không gom mọi thông số vào một màn hình và không xếp thành một trang quản trị dài. `#overview` tách trạng thái hệ thống, lưu lượng/độ trễ, và năng lực/tài nguyên. `#ingress` tách yêu cầu đang xử lý, kết quả/độ trễ, và điều phối/giới hạn. `#egress` tách HTTP quản lý, tunnel CONNECT, tunnel giữ sẵn, và tuyến/phục hồi. Mỗi tab có đủ trạng thái, phạm vi phép đo và dữ liệu để làm việc trong ngữ cảnh đó; bảng nhiều dòng cuộn/phân trang riêng. `#queue` chỉ là bookmark chuyển về ingress. Polling giữ tab, scroll và input đang sửa. Provider & combo tách quản lý provider, thành viên combo thực tế, chính sách 9Router và template; metadata dài và tài nguyên nâng cao mở theo nhu cầu.

Cài đặt dùng `#settings?section=ingress|http|egress|inventory|schedules|rules|runtime|presets|appearance`. Scope `ingress` là điều phối/retry/phản hồi đầu vào; `http` là timeout kết nối, timeout mỗi lượt và ngân sách bộ nhớ dùng chung với bridge HTTP quản lý; `egress` là CONNECT với ngân sách thiết lập riêng. Kho/kiểm tra, lịch/lưu sự kiện và quy tắc có scope riêng. Lưu scope đọc `summary.config` mới nhất rồi chỉ hợp nhất trường đã sửa trước khi gửi `settings` qua `/control`; giữ bản nháp scope khác, chặn xung đột cùng trường và dẫn lỗi tới trường cần sửa. Khôi phục chỉ lấy lại scope hiện tại từ máy chủ. `runtime` dùng API `runtime` riêng để lưu/khởi động lại gateway; thay cổng router mới cần restart 9Router. Preset/JSON là thay toàn bộ cấu hình vận hành, không phải lưu scope; appearance lưu trong trình duyệt.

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

## Profile và relay do ứng dụng quản lý

Lưu, nhân bản, tắt hoặc xóa profile chỉ chuẩn bị cấu hình mong muốn. Relay tiếp tục dùng cấu hình và danh tính của lần áp dụng thành công gần nhất; lưu và xem trước không đổi hoạt động. Nếu áp dụng lỗi một phần, tài nguyên 9Router có thể đã thay đổi nhưng relay giữ cấu hình hoạt động cũ; cần sửa lỗi và áp dụng lại.

**Provider & route** lưu cấu hình mong muốn riêng với trạng thái tài nguyên 9Router. Lưu, nhân bản hoặc xóa chỉ đổi cục bộ; Xem trước kiểm tra phân bổ và lập kế hoạch, Áp dụng đối chiếu rồi cập nhật node, connection và combo qua API. Tài nguyên dành riêng mang tên `anydrip/profile/<id>`, model có prefix riêng `ad-<id>`. Xóa cục bộ giữ trạng thái dọn từ xa cho lần áp dụng sau. Khi lỗi một phần, đọc kết quả từng profile và áp dụng lại sau khi sửa nguyên nhân; không giả định tất cả ghi đã hoàn tác. Combo giữ các thành viên không do ứng dụng quản lý.

API key được tham chiếu qua tên biến môi trường `ANYDRIP_KEY_*`, không lưu key trong profile. Mỗi profile có Client ID và Machine ID độc lập, sinh ở server khi tạo/nhân bản và giữ khi sửa. Kết nối 9Router trỏ về bridge cục bộ; bridge xác thực request, chọn proxy đủ điều kiện, rồi relay gửi credential và các header danh tính đã cấu hình tới upstream. Header ứng dụng và User-Agent không tạo máy ảo, danh tính trình duyệt hoặc cách ly TLS. OAuth do dashboard 9Router quản lý.

Proxy `exclusive` dành endpoint riêng, `sticky` giữ phân bổ chia sẻ ổn định, `round-robin` và `random` chọn theo request, `manual` ghim endpoint còn đủ điều kiện. Chỉ `direct` chủ động bỏ proxy; bridge từ chối proxy hết hạn, bị thu hồi hoặc thiếu phân bổ, không âm thầm đi trực tiếp. Danh sách endpoint sử dụng toàn bộ pool được duyệt và còn hiệu lực, độc lập số slot đồng bộ cũ. Tạo 1–50 profile có chỉ số bắt đầu tùy chọn, chỉ số cuối tối đa 1.000.000; số trong tên và `{n}` của keyEnv cùng một chuỗi chỉ số. Mỗi profile vẫn có danh tính độc lập; key dùng chung vẫn chia sẻ quyền và hạn mức do upstream quy định.

Combo có hai chiến lược thực tế: `fallback` (dự phòng) hoặc `round-robin` (luân phiên provider). Profile chung combo phải cùng chiến lược. Đổi chiến lược cả nhóm cần lựa chọn phạm vi rõ ràng: cập nhật bản nháp các profile cùng combo rồi Xem trước và Áp dụng, không kích hoạt ngay khi lưu. Ưu tiên nhỏ đứng trước, hòa theo ID; thứ tự model trong mỗi profile và thành viên không thuộc ứng dụng được giữ. Fallback theo thứ tự này không có nghĩa mỗi thành viên chỉ nhận một lần gọi: executor 9Router có thể thử lại cùng provider trước khi chuyển thành viên. Luân phiên proxy và luân phiên combo là hai quyết định độc lập, không có chiến lược random combo được suy ra từ random proxy.

Khám phá model đọc kết nối thực tế sau Áp dụng thành công; không suy đoán ID khi danh sách rỗng hay upstream không hỗ trợ discovery. Nếu chưa biết model, lưu profile tắt, Áp dụng để có kết nối, khám phá rồi chọn model, bật, lưu và Áp dụng lại. GET models được xác thực qua bridge cho profile đã áp dụng dù inference của profile đang tắt; request inference của profile tắt vẫn bị từ chối. Discovery dùng cấu hình đang chạy, không phải API root/key/proxy đang sửa trong form.

### Chính sách phục hồi provider

| Quan sát | Hành vi cho request sau | Không thực hiện |
| --- | --- | --- |
| Binding sticky/exclusive mất điều kiện; hoặc đạt ngưỡng lỗi resolve/kết nối/tunnel proxy xác định | Nếu được bật, cấp endpoint đủ điều kiện khác, giữ ràng buộc dành riêng; tạm tránh endpoint lỗi và lên lịch probe | Không tự đi direct, không thay proxy manual, không phát lại request relay |
| Timeout/reset/TLS/DNS upstream chưa rõ nguồn hoặc upstream 5xx | Tính lỗi tạm thời provider; đủ ngưỡng thì cooldown. Nếu đã dùng proxy, có thể đánh dấu cần probe | Không kết luận proxy có lỗi chỉ từ dấu hiệu mơ hồ, không thu hồi global trust |
| Upstream 401/403 | Dừng đến khi đặt lại sức khỏe / Áp dụng thành công, hoặc cooldown có thời hạn theo cấu hình | Không tạo danh tính/tài khoản mới, không xoay proxy |
| Upstream 429 | Cooldown ít nhất thời gian cấu hình và `Retry-After` nếu dài hơn | Không xoay danh tính hoặc proxy để né hạn mức |
| Thành công | Xóa chuỗi lỗi liên tiếp của profile | Không tự chữa trạng thái proxy khác |
| Hủy request, từ chối admission, queue/deadline cục bộ | Ghi kết quả đúng tầng quan sát | Không làm xấu sức khỏe upstream/proxy |

Mặc định ngưỡng lỗi proxy 2, tránh proxy 60 giây; ngưỡng lỗi provider 3, cooldown 30 giây; 401/403 dừng thủ công (thời gian cooldown tùy chọn 300 giây); 429 chờ tối thiểu 60 giây. Ngưỡng cấu hình 1–100 lần, thời gian 1–86.400 giây. Chính sách mới chỉ có hiệu lực sau Áp dụng thành công. Trạng thái sức khỏe lưu riêng với cấu hình mong muốn/đang chạy. Đặt lại sức khỏe không tạo probe, không chứng minh key đã đúng và không thay cấu hình. Cooldown tự hết hạn theo thời gian; kết quả request của cấu hình cũ không được làm xấu cấu hình vừa áp dụng/đặt lại.

**Retry có nhiều tầng độc lập.** AnyDrip không tự phát lại trong relay profile; điều đó không tắt executor retry của 9Router. Trong bản 9Router 0.6.5 đã đối chiếu, chính sách executor chung được biên dịch sẵn cho HTTP 503 cho phép lần đầu cộng tối đa ba lần thử lại cùng URL/account, rồi mới trả kết quả lỗi để xử lý account/combo fallback. Cooldown AnyDrip có thể chặn lần gọi bridge tiếp theo trước khi nó tới upstream, nên số bridge attempts và số POST thực sự tới upstream có thể khác nhau. Đây không phải cấu hình retry công khai của combo; form không cung cấp trường retry không được hỗ trợ.

`retries`, retry budget và `X-AnyDrip-No-Retry` chỉ điều khiển tầng gateway AnyDrip → 9Router, không vô hiệu hóa retry nội bộ 9Router. Ngưỡng lỗi/cooldown chỉ áp dụng cho lần gọi bridge tiếp theo, không bảo đảm xử lý đúng một lần cho request client. Retry ở bất kỳ tầng nào có thể tăng độ trễ, chi phí hoặc lặp tác dụng phụ nếu upstream đã xử lý POST trước khi trả lỗi/ngắt kết nối; không coi fallback hay tắt retry gateway là cam kết một POST upstream duy nhất.

### Các hop mạng và ranh giới quan sát

```text
Client → listener Gateway → 9Router → bridge profile / native slot → relay CONNECT → proxy → upstream
                     ↑ riêng routerProxy                              ↑ pool/profile
```

`routerProxy` chỉ là proxy tường minh của transport Gateway → 9Router, mặc định để trống là trực tiếp. Không tự cấp proxy công cộng ở hop mang key 9Router và prompt này. Với 9Router loopback nên để trống, chỉ dùng endpoint tin cậy nếu cần. Pool/profile điều khiển hop relay → upstream, không thay listener hoặc đường tới API quản trị. Listener có thể mở ra LAN nhưng API quản trị vẫn loopback và không có đăng nhập đa người dùng. Proxy không cung cấp cách ly VM, tài khoản hay TLS fingerprint.

Tổng quan và log tách ba tầng: **ingress** nhận/chấp nhận/từ chối và kết quả cuối request client; **router** là từng lần transport gateway gọi 9Router, gồm các lần retry; **upstream** chỉ là request/rejection qua relay do ứng dụng quản lý. Một request client có thể sinh nhiều router attempts, và 9Router có thể gọi nhiều relay qua fallback; không cộng các tầng thành tổng traffic. Số legacy gateway thuộc ingress, không cộng lại relay. Các giới hạn queue/active thông thường không được hiểu là cap của relay. Provider không qua bridge không có số liệu upstream đầy đủ, cần hiển thị không có dữ liệu thay vì khẳng định không có lỗi.

`errorSource` chỉ cho biết lỗi được quan sát ở gateway, transport/phản hồi router hoặc transport/phản hồi provider; phản hồi 502 từ 9Router không xác định chắc chắn nguyên nhân provider/proxy phía sâu hơn. Số liệu không chứa body, credential hay giá trị header danh tính. Tải hiện tại là snapshot; RPS/RPM là cửa sổ trượt; kết quả và histogram tích lũy từ khi tiến trình khởi động. Tiến trình 9Router đang chạy khác với API quản trị đã xác thực/kết nối.

`summary.gateway.ingress/router/upstream.duration` là histogram thời gian hữu hạn theo đúng sự kiện hoàn tất từng chặng; CONNECT có `summary.proxyRelay.setupDuration` chỉ cho setup phiên người dùng thành công, không lấy mẫu warm nền. Shape gồm `count`, `avgMs`, `minMs`, `maxMs`, `p50Ms`, `p95Ms`, `p99Ms`, `approximate:true`; min/max/phân vị là `null` khi không có mẫu. Phân vị là cận trên bucket xấp xỉ (UI ghi ≈), không phải mẫu đo chính xác hoặc lịch sử vô hạn. Không suy diễn số 0 hoặc tỷ lệ thành công khi thiếu mẫu.

UI tách tải hiện tại, kết quả từ lúc tiến trình khởi động (`startedAt`, `uptimeMs`), cửa sổ tốc độ 1 giây, độ trễ và tài nguyên; lịch sử lưu SQLite không thay cho cửa sổ tiến trình. Mỗi tỷ lệ cần cùng tập mẫu và mẫu số hiển thị. `oldestQueuedMs` bằng 0 khi queue rỗng; `reservedBytes / bufferBudgetBytes` là đặt chỗ trên ngân sách buffer dùng chung ingress/HTTP quản lý, không phải RAM tiến trình hay hai cap để cộng. Logical ingress requests, router transport attempts, managed HTTP và opaque CONNECT là bốn tập quan sát riêng; HTTP status không đủ kết luận proxy hỏng, CONNECT không biết status/token/model latency.

Pool inventory đếm toàn bộ endpoint; đủ điều kiện cần bật + trusted + approved + healthy + còn hạn + giao thức được cấu hình. Target là số slot pool cũ đồng bộ sang 9Router, không giới hạn candidates của profile. Nhu cầu provider dựa cấu hình đang chạy: một endpoint mỗi profile exclusive đang bật, thêm dung lượng chia sẻ nếu có profile dùng pool khác; direct không cần proxy. Required là mức cần đáp ứng giữa target và nhu cầu provider; spare chỉ tính endpoint thực sự đủ điều kiện. Các nhóm stale/quarantine/disabled có thể chồng nhau, không cộng tùy tiện. Dashboard hiển thị riêng profile mong muốn, đang áp dụng, chờ thay đổi và trạng thái ready/pending/cooldown/paused/disabled; bản nháp tắt/xóa chưa chứng minh relay cũ đã ngừng.

## Relay CONNECT và warm tunnel pool

`network::ProxyRelay` phục vụ CONNECT đã xác thực trên listener admin loopback; listener gateway thông thường không nhận CONNECT. Control cấp lease scope/generation cho native slot và profile đã áp dụng. Native pool đồng bộ thành URL loopback có secret instance nội bộ; chỉ slot AnyDrip hiện hành được cấp quyền, pool bên ngoài được giữ nguyên. Secret không xuất hiện trong summary/log/diff. Profile direct vẫn bỏ proxy có chủ đích; các mode khác fail closed, không fallback direct.

Cap listener console/admin là `2 × --connections + 32`: managed `/bridge` cùng CONNECT dùng hai kết nối, giữ 32 chỗ cho control. Cap phiên ProxyRelay hiệu lực là `min(--connections, proxyRelayMaxActive)`; `proxyRelayMaxActive` mặc định 1024, khoảng 1–1024. Đầy cap từ chối phiên mới bằng `local_capacity`; hạ cap hoặc warm target không kết thúc inference đang chạy. Cap listener gateway thông thường không đổi. `summary.proxyRelay.activeLimit` báo cap hiệu lực, không lấy giới hạn admission HTTP làm cap CONNECT.

Relay race các CONNECT thực tới authority với giới hạn parallel, per-route setup và tổng budget. `proxyRelayMaxAttempts` mặc định 100 (1–100) giới hạn số route ứng viên khác nhau cho mỗi CONNECT đầu vào, không phải retry model. `proxyRelayHedgeMs` mặc định 0 (0–10000 ms): 0 giữ delay thích nghi 25–100 ms, giá trị dương đặt delay mở ứng viên trong setup budget còn lại. Summary công bố `routeAttemptLimit` và `hedgeDelayMs` (0 nghĩa tự động). Sau winner phải còn hợp lệ mới dùng; warm keyed bởi scope/generation/authority/route không được dùng xuyên danh tính. TLS được chuyển opaque, không MITM; warmup không gửi target TLS, POST, credential hoặc prompt. Khi đã chuyển byte ứng dụng không replay hay chuyển route. Setup budget không phải timeout model sau handshake.

Warm pool khác inventory: fixed có target idle `proxyRelayWarm`, adaptive dùng arrival/setup EWMA của nhu cầu thật để chọn giữa Warm và WarmMax. Warm = 0 hoặc MaxWarm = 0 tắt nền. MaxWarm tính cả idle và background opening toàn cục. Chỉ scope/đích hoạt động trong DemandSec được replenish; reconcile khi consume/fail/TTL/config và timer hữu hạn, kiểm tra lại lease trước mở và commit. Tunnel chết, hết hạn, mất quyền/thế hệ, thừa target hay inactive bị thu hồi, không xóa inventory hay ngắt active inference. Circuit route dùng cooldown tăng tối đa 8× và một half-open; hủy/local capacity không làm xấu route.

Cấu hình/bounds đầy đủ ở [README](../README.md#intelligent-proxy-relay-và-warm-pool). `summary.proxyRelay` và stage `proxy` / area `proxyRelay` ghi số CONNECT, warm targets/ready/pending/deficit, circuit, setup ms và opaque bytes. Những số này gồm native + managed tunnel nhưng không cộng vào HTTP ingress/router/upstream; native TLS không cho biết provider HTTP status, token hay model latency. Proxy không tạo VM hoặc cách ly danh tính TLS. Retry nội bộ 9Router vẫn độc lập.

## Vòng đời request và giới hạn

Gateway nhận HTTP/1.1 và giữ body request trong giới hạn 16 MiB. Không hỗ trợ WebSocket hoặc HTTP/2 trực tiếp. Các giới hạn toàn cục và theo nhãn cùng có hiệu lực. Thời gian chờ queue, deadline và số lần thử đều hữu hạn. Bộ đếm tại dashboard đo ở gateway, không phản ánh chắc chắn provider sau fallback. Lịch sử biểu đồ được lấy mẫu khi mở tab.

Passthrough ưu tiên trả sớm. Initial Buffer cho phép kiểm tra phần đầu. Full Buffer đánh đổi thời gian nhận byte đầu để kiểm tra toàn bộ. Adaptive chọn cách xử lý tùy response. Khi đã gửi một phần cho harness, lỗi tiếp theo kết thúc stream và được ghi nhận, không phát lại. Tham chiếu [định dạng SSE](https://html.spec.whatwg.org/multipage/server-sent-events.html) và [tính lặp an toàn của HTTP](https://www.rfc-editor.org/rfc/rfc9110.html#section-9.2.2). Upstream có thể đã xử lý request trước khi ngắt kết nối. Với thao tác có tác dụng phụ, `X-AnyDrip-No-Retry` chỉ ngăn retry của gateway AnyDrip; vẫn phải tính đến retry nội bộ 9Router và tính lặp an toàn của upstream, không có cam kết xử lý đúng một lần trên toàn chuỗi.

## Kiểm chứng

- `tests/unit` kiểm tra logic lõi. `tests/integration/gateway.py` chạy gateway với máy chủ kiểm thử trên loopback.
- `tests/integration/managed.py` khởi chạy bản portable trong thư mục state tạm, dùng 9Router thật với upstream thử cục bộ và kiểm tra quản trị, đổi cổng, đồng bộ và vòng đời tiến trình.
- `python tests/integration/provider_runtime.py out/build/anydrip.exe --release state/releases/0.6.5` dùng release 0.6.5 thật đã cache qua liên kết chỉ đọc trong state tạm: 5 proxy loopback, 5 profile `exclusive` (`recovery.rotateProxy=false`), 5 node/connection và một combo 5 thành viên. Origin xác định là fixture cục bộ, không phải public provider hay phép thử quota. Bài thử có assertion route riêng, round-robin/fallback theo retry native, thu hồi endpoint, redaction/idempotency, stream không replay bởi AnyDrip và telemetry đúng chặng; không suy ra native 9Router không retry POST. `--serve` giữ 5 route managed tới Ctrl+C và bỏ pha native pool. Chạy thường giải phóng exclusive trước khi kiểm tra native pool riêng; không dùng state đang chạy của người dùng.
- `tests/lab` chạy và so sánh kịch bản bằng CLI. Chưa có trình biên tập Test Lab trực quan hay mô phỏng đầy đủ tài khoản, thiết bị và mạng. Các bài thử không chứng nhận tương thích với mọi nhà cung cấp hoặc mọi loại SSE. Không gửi danh tính giả đến dịch vụ thật.
