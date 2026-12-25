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

- **Cài đặt** chia theo phạm vi tác động, với thanh **Lưu / Khôi phục** của nhóm đang chọn. **Đầu vào** (`#settings?section=ingress`) quản lý hàng đợi, điều phối, retry và cách phát phản hồi; **HTTP dùng chung** (`http`) quản lý timeout kết nối, timeout mỗi lượt và ngân sách bộ nhớ cho cả đầu vào lẫn bridge HTTP quản lý. **CONNECT đầu ra** (`egress`) có ngân sách thiết lập tunnel riêng, giữ sẵn và phục hồi tuyến. **Kho proxy & kiểm tra** (`inventory`), **Lịch & lưu sự kiện** (`schedules`) và **Quy tắc điều phối** (`rules`) tách riêng. Chu kỳ bằng 0 tắt từng tác vụ tương ứng.
- **Lưu nhóm này** chỉ hợp nhất trường đã sửa của nhóm hiện tại vào cấu hình mới nhất từ máy chủ; áp dụng ngay, không restart và giữ bản nháp nhóm khác. Trạng thái hiển thị bản nháp, thời điểm nhận và thay đổi phía máy chủ. Nếu cùng trường đã đổi khác bản nháp, lưu bị chặn thay vì ghi đè. **Khôi phục** chỉ nạp lại nhóm hiện tại từ cấu hình đang áp dụng. Lỗi có liên kết tới trường cần sửa, kể cả trong tab đang ẩn; trường không dùng ở mode hiện tại giữ giá trị kèm lý do. Deadline, mode và nhãn của request đã nhận giữ giá trị lúc vào.
- **Ứng dụng & khởi động** (`runtime`) quản lý địa chỉ, cổng, tiền tố upstream, số kết nối, URL thử proxy, tự khởi động, cập nhật và phục hồi tiến trình. Lưu riêng nhóm này khởi động lại gateway; 9Router chỉ cần restart khi đổi cổng nội bộ. Bản nháp vận hành khác được giữ; đổi cổng quản trị sang origin trình duyệt khác có cảnh báo vì không chuyển được bản nháp sang cổng mới.
- **Bộ cấu hình toàn bộ** (`presets`) nhập JSON, xuất file, cập nhật hoặc lưu bản sao với tên mới. Áp dụng preset/JSON thay toàn bộ cấu hình vận hành, không phải lưu nhóm; không thay cấu hình tiến trình hay giao diện. **Giao diện** (`appearance`) tự lưu theo trình duyệt. Dùng Ctrl+K để tìm nhanh.
- `config/defaults.json` chứa thông số khởi chạy ban đầu, `config/gateway.json` cấp giá trị lần đầu cho gateway. Sau đó app dùng `state/runtime.json` và `state/gateway.sqlite`. Đặt `ANYDRIP_HOME` để tách instance trước khi chạy. Khi nâng cấp chính AnyDrip, không ghi đè thư mục state.
- **JSON nâng cao** là thao tác toàn bộ cấu hình vận hành, không giới hạn ở nhóm đang mở; xem xác nhận trước khi gửi. Các khóa giới hạn nhóm và phân ưu tiên theo harness có dạng sau.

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

Harness có thể gửi `X-AnyDrip-Harness: ide` và `X-AnyDrip-No-Retry: 1`. Các header điều khiển này được loại bỏ trước khi chuyển tiếp. `X-AnyDrip-No-Retry` chỉ tắt retry của gateway AnyDrip, không tắt retry nội bộ 9Router. Nhãn provider suy từ prefix model nên có thể khác provider cuối cùng sau fallback của 9Router. Không dùng nhãn do client khai báo làm ranh giới phân quyền.

## Intelligent proxy relay và warm pool

**Cài đặt → CONNECT đầu ra** (`#settings?section=egress`) quản lý thiết lập tunnel, giữ sẵn và phục hồi tuyến, không phải kho endpoint/scanner hay `routerProxy` của hop Gateway → 9Router. Đường upstream là `9Router → native slot / bridge profile → relay CONNECT loopback → proxy đủ điều kiện → provider`. Đồng bộ lại pool AnyDrip để native slot dùng relay đã xác thực; pool không thuộc AnyDrip không bị viết lại. Secret instance lưu nội bộ, không hiển thị trong dashboard/log hay bản xem trước.

| Thiết lập | Mặc định | Khoảng / ý nghĩa |
| --- | --- | --- |
| `proxyRelayMode` | `adaptive` | `adaptive` hoặc `fixed` |
| `proxyRelayWarm` | 1 | 0–4, min adaptive / target fixed mỗi scope + host:port; 0 tắt warm nền |
| `proxyRelayWarmMax` | 3 | 1–8, trần adaptive, phải ≥ Warm |
| `proxyRelayMaxWarm` | 16 | 0–128, trần toàn cục idle + mở nền; 0 tắt warm, không tắt CONNECT theo yêu cầu |
| `proxyRelayWarmTtlMs` | 5000 | 100–60000 ms idle tối đa |
| `proxyRelayDemandSec` | 60 | 1–600 giây hoạt động gần đây |
| `proxyRelayParallel` | 2 | 1–4 ứng viên CONNECT đồng thời |
| `proxyRelayMaxActive` | 1024 | 1–1024 phiên; cap hiệu lực = min(cap TCP relay theo listener, giá trị này); đầy trả `local_capacity`, giảm cap không ngắt phiên đang chạy |
| `proxyRelayMaxAttempts` | 100 | 1–100 route ứng viên khác nhau tối đa cho một CONNECT đầu vào; không phải số retry/replay model |
| `proxyRelayHedgeMs` | 0 | 0–10000 ms; 0 dùng độ trễ mở ứng viên thích nghi 25–100 ms, >0 đặt độ trễ trong setup budget còn lại |
| `proxyRelayConnectMs` | 1000 | 50–10000 ms mỗi route, thực tế min(connect, budget) |
| `proxyRelayBudgetMs` | 2000 | 100–30000 ms toàn bộ setup |
| `proxyRelayCooldownMs` | 15000 | 100–300000 ms cooldown route ban đầu, backoff tối đa 8× |

Fixed giữ target idle; adaptive dùng tốc độ request thật và thời gian setup để tăng target giữa min/max. Chỉ đích có nhu cầu đã xác thực mới được bổ sung; pending tính vào capacity để tránh mở quá mức. Tunnel được thu hồi khi chết, hết TTL, không hoạt động, mất quyền/thế hệ hoặc thừa target; không xóa inventory hay ngắt inference đang chạy. Thiếu capacity có thể khiến target không đạt. Thất bại chỉ đưa route vào cooldown và tái kiểm tra, không tự thu hồi trust.

Race là CONNECT thật, không phải probe bảo đảm: không gửi prompt, key, POST hoặc target TLS trong warmup; TLS vẫn đầu-cuối, không MITM. Chỉ chọn/thử đường khác trước khi dữ liệu ứng dụng được chuyển; sau đó không replay. Warm có thể chết. Setup budget không cắt mọi model/stream chậm sau handshake; timeout/deadline inference quản lý vẫn độc lập. Retry nội bộ 9Router 0.6.5 (HTTP 503: ban đầu + tối đa 3 retry) không có thiết lập công khai để tắt ở đây.

**Kết nối đầu ra** có các tab riêng cho **HTTP quản lý**, **Tunnel CONNECT**, **Tunnel giữ sẵn**, và **Tuyến & phục hồi**. Mỗi tab đặt trạng thái hiện tại, kết quả và bảng dữ liệu liên quan trong cùng ngữ cảnh. CONNECT phân biệt phiên đang thiết lập, đã mở, kết quả đóng phiên và byte mã hóa; giữ sẵn phân biệt target, ready, pending, deficit và giới hạn chung. Nhật ký chọn stage `proxy`, module `proxyRelay` để đọc chọn tuyến, bổ sung/thu hồi và lỗi thiết lập. Đây không phải HTTP requests/status hoặc token; không cộng với ingress/router/upstream.

## 9Router riêng và cập nhật

Gói cài đi kèm release khóa trong `config/release.json`. App xác minh SHA-512 trước khi giải nén. Nó dùng dashboard/API của release, không ghi thẳng database 9Router. Trong **Cài đặt → Ứng dụng & khởi động**, chọn **Kiểm tra phiên bản** rồi **Cập nhật** khi có bản mới. Kiểm tra định kỳ mặc định 24 giờ. Tự cài mặc định tắt.

Trước khi đổi bản, app tải và kiểm tra gói, xả queue, dừng tiến trình riêng, sao chép thư mục dữ liệu vào vị trí mới và kiểm tra API cùng dashboard. Chỉ sau đó mới ghi manifest. Khởi động lỗi sẽ thử chạy lại bản trước. **Quay về** dùng lại cả dữ liệu ở thời điểm trước nâng cấp. Không tự gộp dữ liệu phát sinh sau khi nâng cấp. Các bản cũ tiếp tục chiếm dung lượng để phục hồi.

## Proxy và provider

- Thêm nguồn URL không chứa thông tin đăng nhập hoặc `file:list.txt` đặt trực tiếp trong `state/sources`. Mỗi dòng là IPv4:port, tùy chọn prefix http, https, socks4 hoặc socks5. URL nguồn chỉ dùng để lấy danh sách. Nút **Thu thập** không tự bật scanner. Import thủ công cho phép địa chỉ nội bộ, chỉ nhập hạ tầng được cấp phép.
- Đặt URL probe do bạn kiểm soát, không có secret, query hay dữ liệu nhạy cảm. GET qua proxy phải trả 204 hoặc nội dung `anydrip-ok`. Không dùng tài khoản, model hay prompt thật với proxy công cộng. Endpoint thử phải phù hợp với chính sách mạng và hỗ trợ lưu lượng kiểm thử.
- Dùng **check**, **trust** rồi **approve** chỉ với hạ tầng tin cậy được phép sử dụng. **Đối chiếu** xem diff trước khi đồng bộ. Các slot `anydrip/1`, `anydrip/2`… dành riêng cho ứng dụng. Slot dư bị tắt để bảo toàn ID. Dùng dashboard 9Router để xóa hẳn slot đã gỡ liên kết nếu cần. Khi bật đồng bộ định kỳ, chỉ các endpoint đủ điều kiện và còn hạn mới được chọn. Hãy bật lịch kiểm tra ngắn hơn thời hạn hiệu lực.
- **Provider & route → Tạo / tạo hàng loạt** tạo profile OpenAI-compatible (Chat Completions/Responses) hoặc Anthropic-compatible (messages, lựa chọn `chat`). Nhập API root upstream, tên biến môi trường `ANYDRIP_KEY_...` đã đặt trước khi khởi động, combo đích và model ID upstream (mỗi dòng một ID, giữ nguyên dấu `/`). Số lượng 1–50, chỉ số bắt đầu 1–1.000.000 và chỉ số cuối không quá 1.000.000. Xem trước trực tiếp tên được thêm số và `{n}` trong tên biến key. Tạo hàng loạt luôn sinh danh tính riêng, không nhận ID nhập tay; dùng chung key không tạo quota riêng. Không nhập API key thật vào form.
- Quy trình kích hoạt: **Lưu bản nháp cục bộ → Xem trước → Áp dụng sang 9Router**. Lưu không ghi từ xa; Xem trước đọc đối chiếu và kiểm tra phân bổ, không kích hoạt. Chỉ khi kết quả xác nhận áp dụng thành công mới đổi cấu hình relay. Đọc thông báo và lỗi trước phần chẩn đoán mở rộng; áp dụng có thể ghi một phần tài nguyên từ xa, không phải transaction. Sửa nguyên nhân và áp dụng lại, không giả định lỗi đồng nghĩa đã hoàn tác.
- Mỗi profile mới hoặc nhân bản được server sinh Client ID và Machine ID độc lập; sửa giữ danh tính hiện có. Có thể đổi giá trị, tên header và User-Agent. Relay thực sự chuyển tiếp các header đó; đây không phải danh tính hệ điều hành, trình duyệt, máy ảo hay cách ly TLS, và không tạo tài khoản hoặc quota độc lập. Muốn dùng tài khoản riêng, tham chiếu keyEnv được cấp phép riêng cho từng profile (bulk hỗ trợ `{n}`). OAuth và trường đặc thù vẫn cấu hình trực tiếp trong tab 9Router.
- Proxy profile có `exclusive` (dành riêng), `sticky` (chia sẻ ổn định), `round-robin`/`random` (chọn mỗi request), `manual` (ghim endpoint đủ điều kiện) và `direct` (chủ động không qua proxy). Bridge cưỡng chế lựa chọn; endpoint phải bật, trusted, approved, healthy và còn hạn. Thiếu proxy sẽ báo lỗi, không tự chuyển direct. Phân bổ dùng toàn bộ pool đủ điều kiện, không chỉ số slot mục tiêu.
- Sau lần áp dụng đầu tiên, dùng **Sửa → Khám phá model thực tế** để lấy model qua kết nối đang áp dụng. Chọn model để thêm vào form; kết quả rỗng hoặc lỗi không tự tạo model và không xóa danh sách nhập tay. Lưu rồi áp dụng lại để đổi model hoạt động. **Tải gợi ý combo** chỉ đọc danh sách; có thể nhập tên combo mới. Chọn **Dự phòng theo thứ tự** hoặc **Luân phiên provider**; mọi profile cùng combo phải cùng chiến lược. Ưu tiên 1–1.000.000: số nhỏ đứng trước, hòa theo ID profile; thứ tự model trong từng profile được giữ. Chiến lược combo khác với luân phiên/ngẫu nhiên proxy. Thành viên combo không thuộc app được giữ lại. **Xóa cục bộ** chờ Áp dụng thành công để dọn tài nguyên từ xa.
- Danh sách profile là cấu hình mong muốn: lưu, nhân bản, tắt hoặc xóa chưa đổi cấu hình đang chạy. Relay giữ cấu hình và danh tính của lần áp dụng thành công gần nhất. Xem trước không đổi hoạt động. Nếu áp dụng lỗi một phần, một số tài nguyên 9Router có thể đã được ghi nhưng relay vẫn dùng cấu hình cũ; sửa lỗi rồi áp dụng lại.
- Khi đổi chiến lược của một combo đã có nhiều provider, form liệt kê tên/số provider bị ảnh hưởng. Chỉ khi tích **Áp dụng chế độ này cho mọi provider trong combo…** mới lưu đổi chiến lược cả nhóm; mặc định không tích. Đây vẫn là thay đổi bản nháp, cần Xem trước và Áp dụng thành công mới hoạt động.
- Nhóm **Phục hồi lỗi** đặt rõ ngưỡng 1–100 lần và thời gian 1–86.400 giây. Mặc định: tự thay proxy dành riêng/chia sẻ ổn định; 2 lỗi proxy xác định thì tránh proxy 60 giây; 3 lỗi tạm thời provider thì chờ 30 giây; 401/403 dừng đến khi đặt lại sức khỏe hoặc áp dụng thành công; 429 chờ ít nhất 60 giây và lâu hơn nếu `Retry-After` yêu cầu. Có thể chọn 401/403 chờ có thời hạn (mặc định 300 giây). Đây là cấu hình bản nháp đến lần Áp dụng thành công.
- Lỗi resolve/kết nối/tunnel proxy xác định mới được tính là lỗi proxy để thay endpoint ở request sau. Timeout/reset/TLS hoặc lỗi upstream chưa rõ nguồn chỉ tính lỗi tạm thời provider và có thể lên lịch probe; không tự kết luận proxy hỏng. 401/403 không đổi proxy/danh tính; 429 không xoay danh tính để vượt hạn mức. Hủy request, queue đầy và deadline cục bộ không làm xấu sức khỏe provider. Relay AnyDrip không tự phát lại request đã lỗi; tuy nhiên 9Router có thể thử lại cùng provider trước khi combo chuyển sang provider tiếp theo theo ưu tiên. Giới hạn retry ở gateway không tắt retry nội bộ 9Router. Ngưỡng/cooldown chỉ chặn các lần gọi bridge tiếp theo, không bảo đảm một POST upstream cho mỗi request client; retry có thể tăng độ trễ, chi phí và lặp tác dụng phụ. Không coi chế độ fallback hoặc tắt retry gateway là cam kết xử lý đúng một lần.
- Mỗi profile hiển thị **Sẵn sàng / Chờ áp dụng / Đang chờ hồi phục / Đã tạm dừng / Đã tắt**, lỗi và thời điểm gần nhất, cấu hình relay hiện tại và phân bổ bản nháp riêng. **Đặt lại sức khỏe** chỉ xóa chặn/lỗi cục bộ để request mới có thể thử; không xác minh key, không probe và không đổi cấu hình. Sửa key hoặc quyền trước khi khôi phục lỗi xác thực. Form giữ nội dung khi làm mới, truy vấn thất bại và hỏi trước khi bỏ thay đổi chưa lưu.
- Truy vấn JSON, template, batch và watch vẫn nằm ở phần nâng cao. Batch trả kết quả riêng từng lệnh, không phải transaction chung.

```json
{"resource":"providers","method":"POST","body":{"provider":"openai","name":"Lab","keyEnv":"ANYDRIP_KEY_LAB"}}
```

## Các hop mạng và cách đọc Tổng quan

**Tổng quan** (`#overview`) là bảng sức khỏe theo ranh giới đo và danh sách vấn đề tối đa 5 mục, không phải dãy thẻ số tổng hợp. **Relay đầu vào** (`#ingress`) có tab **Hàng đợi / hoạt động**, **Mã lỗi & điều phối**, **Thống kê chặng**, **Giới hạn áp dụng**; bookmark `#queue` chuyển về `#ingress`. **Relay đầu ra** (`#egress`) có **Binding / profile**, **HTTP được quản lý**, **CONNECT / route**, **Thống kê đầu ra**. Mỗi tab có vùng nội dung cuộn riêng; polling giữ tab, vị trí cuộn và bản nhập đang thao tác. **Provider & route** cũng tách profile quản lý, tài nguyên 9Router, template và sức khỏe thành các tab; bản nháp cục bộ không đồng nghĩa đã áp dụng.

```text
Client → Gateway đầu vào → 9Router → Relay profile cục bộ → Proxy profile → Upstream
                                                   (hoặc direct được chọn rõ ràng)
```

- Proxy pool/profile chỉ áp dụng ở hop **relay → upstream**. Tùy chọn riêng **proxy gateway → 9Router** không dùng pool công cộng tự động; mặc định hop này trực tiếp. Chỉ đặt endpoint tin cậy khi thực sự cần: nó có thể thấy API key 9Router và prompt. Với 9Router cùng máy, nên để trống. API quản trị luôn loopback; mở listener gateway ra `0.0.0.0` không bổ sung xác thực quản trị đa người dùng.
- **Trước 9Router (ingress)** đếm request client nhận/chấp nhận/từ chối, queue và kết quả cuối; **9Router** đếm từng lần gateway gửi tới router, nên có thể lớn hơn ingress do retry; **Sau 9Router (upstream)** chỉ đếm request qua relay profile được AnyDrip quản lý. Provider/OAuth không qua relay không có thống kê upstream đầy đủ: “không có dữ liệu” không có nghĩa không có lỗi.
- Một lỗi `502` trả từ 9Router chỉ chứng minh đã quan sát phản hồi lỗi tại hop router, không chứng minh proxy hay provider nào là nguyên nhân. Log có tầng và nguồn lỗi quan sát để khoanh vùng, không chứa prompt/API key. Không cộng ingress, router và upstream thành tổng số request: đó là các góc đo khác nhau của cùng luồng.
- Pool **tổng inventory**, **đủ điều kiện**, **slot mục tiêu**, **nhu cầu provider** và **dự phòng** là các số khác nhau. Một proxy chỉ đủ điều kiện khi bật, trusted, approved, healthy, còn hạn và đúng giao thức; không phải mọi proxy đã thu thập/kiểm tra đều dùng được. Profile dành riêng cần một endpoint mỗi profile; các profile chia sẻ/luân phiên cần dung lượng dùng chung. Các nhóm trạng thái như stale, disabled và quarantine có thể giao nhau, không cộng để suy ra tổng inventory.
- Trạng thái tiến trình 9Router đang chạy không chứng minh API quản trị đã xác thực/kết nối. Đọc riêng kết nối API, số profile mong muốn/đang áp dụng/chờ thay đổi, sức khỏe provider, lỗi gần đây và số liệu từng tầng. Biểu đồ lấy mẫu khi tab đang mở, không phải lịch sử đầy đủ phía server.
- Bảng thống kê tách **tải hiện tại** (active, queue, tuổi request chờ lâu nhất, used/capacity), **kết quả từ khi khởi động tiến trình**, **độ trễ** và **tài nguyên**. Tốc độ cửa sổ 1 giây, tổng từ khởi động và lịch sử bền vững không cùng cửa sổ; không dùng thay nhau. Tỷ lệ chỉ dùng cùng tập mẫu với mẫu số rõ ràng; chưa có mẫu không hiển thị 100% hay số 0 giả.
- Histogram cố định, bộ nhớ hữu hạn: count/mean/min/max và p50/p95/p99; dấu **≈** chỉ cận trên bucket xấp xỉ, không phải phân vị chính xác. Không có mẫu hiển thị **Chưa có mẫu**; API trả `null` cho min/max/phân vị. HTTP lấy mẫu mỗi lần hoàn tất tại đúng chặng (kể cả lỗi/từ chối); CONNECT chỉ đo setup phiên người dùng đã thành công, không trộn warm nền hay thời gian model.
- `reservedBytes / bufferBudgetBytes` là dung lượng buffer đặt chỗ dùng chung giữa ingress và HTTP được quản lý, không phải RAM tiến trình hay hai ngân sách độc lập. CONNECT chỉ thấy byte upload/download opaque, không thấy HTTP status, token hoặc thời gian model; lỗi HTTP upstream không tự chứng minh proxy hỏng.

## Build và kiểm tra

Trên Windows cần MinGW-w64, CMake 3.22+, Ninja, Python 3.11+, curl, tar và Node.js 24+. Relay CONNECT không chặn IO yêu cầu libcurl ≥ 7.80 có asynchronous DNS resolver; libcurl Windows 8.24 đã khóa đáp ứng yêu cầu này. Nếu thiếu hỗ trợ, relay fail closed trước DNS/dial và báo `unavailableReason` trong stats, không âm thầm đi direct hoặc chặn luồng IO. Các lệnh sau chạy từ repo.

```powershell
python scripts/deps.py
cmake -S . -B out/build -G Ninja
cmake --build out/build
ctest --test-dir out/build --output-on-failure
python scripts/package.py
python tests/integration/managed.py
python tests/integration/managed.py --update
python tests/integration/provider_runtime.py out/build/anydrip.exe --release state/releases/0.6.5
python tests/lab/harness.py out/build/anydrip.exe tests/lab/scenarios/recovery.json --report out/build/run.json
python tests/lab/harness.py out/build/anydrip.exe tests/lab/scenarios/recovery.json --report out/build/next.json --compare out/build/run.json
```

Bản portable ở `dist/AnyDrip`. Chỉ các file được chỉ định mới được đóng gói. Test cập nhật cần mạng để lấy bản 0.6.3 và release mới nhất từ npm.

`tests/integration/provider_runtime.py` dùng 9Router 0.6.5 thật đã cache tại `state/releases/0.6.5` qua liên kết chỉ đọc và state tạm riêng; không tải release hoặc dùng database người dùng. Fixture tạo 5 proxy loopback, 5 profile managed `exclusive` với `recovery.rotateProxy=false`, 5 node/connection riêng và một combo đúng 5 thành viên. Origin cục bộ trả dữ liệu xác định: đây không phải bài thử public provider hay quota. Các assertion bao gồm phân bổ riêng, direct-route POST qua đúng proxy, round-robin, fallback theo nhóm lần thử nội bộ 0.6.5, thu hồi một endpoint không ảnh hưởng bốn route còn lại, redaction, idempotency, streaming và ranh giới telemetry. Thêm `--serve` để giữ 5 route managed và các listener tạm cho thao tác thủ công đến Ctrl+C; chế độ này bỏ pha native pool riêng. Khi chạy bình thường, pha native pool chỉ bắt đầu sau khi giải phóng các binding exclusive.

Chạy gateway riêng với 9Router có sẵn bằng `out/build/anydrip.exe --port 20129 --router http://127.0.0.1:20128 --admin 20130 --state out/build/external`. Trong chế độ đó có thể truyền cookie quản trị hợp lệ bằng `ANYDRIP_ROUTER_COOKIE`. Không dùng chung state với bản managed.

Đọc thêm [kiến trúc, nguồn tham chiếu và giới hạn](docs/architecture.md).
