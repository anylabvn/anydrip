# ANYD-10 — Sửa gốc 2 integration test chập chờn (gateway.py concurrency, proxy_relay.py racing/control_limits)

## Outcome

Tiếp tục từ ANYD-6 (dừng do model region_unsupported). Đã copy 5 file sửa dở của ANYD-6, kiểm lại diff, bỏ trace chẩn đoán trong code sản phẩm, củng cố thêm test dưới tải, commit và push nhánh `story/fix-flaky-integration-tests`.

Kết quả: `ctest` **10/10 pass** (62.64s). Các bài đích pass nhiều vòng dưới tải (chi tiết dưới đây). Không sửa code sản phẩm: nguyên nhân là test phụ thuộc thời gian đo tại fixture Python / wall-clock, không phải lỗi scheduler, rate window hay tunnel/curl_loop.

### Nguyên nhân gốc

- `tests/integration/gateway.py:86-89` (`queueing`, gapMs) và `tests/integration/gateway.py:128-129` (`live_reconfiguration`, maxPerSecond) bản HEAD đo mốc thời gian bằng `s.seen` do ThreadingHTTPServer của fixture ghi khi nhận request. Dưới tải CPU, luồng fixture bị đói CPU nên timestamp lệch/nén (ví dụ thật: `[10329.531, 10330.093, 10330.093]`) dù `InputRelay` đã áp đúng `gapMs`/`maxPerSecond` lúc dispatch (`components/gateway/src/input/scheduler.cpp:78-82,116-119`, `components/gateway/src/input/attempt.cpp:34-40`). Đây là lỗi đo ở test, không phải code sản phẩm.
- `tests/integration/proxy_relay.py:604-660` (`racing`) và `tests/integration/proxy_relay.py:684-770` (`control_limits`) bản HEAD dùng các bound cứng rất sát cho Python fixture (`output.connectMs` 150/200, `output.setupBudgetMs` 300/350), đo `time.monotonic()` phía client (`<.75s`, `<.9s`), dùng `time.sleep(.25)` thay vì chờ trạng thái cooldown/half-open, và giả định thứ tự round-robin/số socket `accepted` khi member probe chạy. Dưới tải, thread SOCKS fixture bị trễ nên setup vượt bound hoặc xảy ra sau các sleep; ngoài ra pha half-open (cooldown 100ms) có thể hết hạn trước khi 4 caller "đồng thời" tới gateway, làm xuất hiện attempt thứ hai. Trace chẩn đoán ANYD-6 trong `components/network/src/curl_loop.cpp` và `components/network/src/tunnel/dialer.cpp` cho thấy arm/fire/relinquish bình thường — không có bằng chứng lỗi sản phẩm ở tunnel/curl loop.

### Cách sửa

- `tests/lab/harness.py:211-229`: thêm helper chung `events(ctl, since, **filters)`, `last_event_id(ctl)`, `wait_event(ctl, since, pick, label, seconds, **filters)` để test chờ sự kiện thật đã lưu trong gateway thay vì sleep/mốc tạm.
- `tests/integration/gateway.py`: `queueing` lấy `X-AnyDrip-Trace` của 3 request từ fixture và đo `at` của event `dispatched` (area=request) trong gateway; assert min gap dispatch ≥75ms với `gapMs=80`. `live_reconfiguration` tương tự: 3 event `dispatched` của 3 request, assert `starts[2]-starts[0] > 0.95s` với `maxPerSecond=2`. Vẫn kiểm đúng hợp đồng gap/rate nhưng đo tại nơi thực thi (gateway), không đo độ trễ thread của fixture.
- `tests/integration/proxy_relay.py`:
  - `RELAY`: `output.connectMs=1000`, `output.setupBudgetMs=2000` (đủ headroom cho SOCKS proxy Python dưới tải), giữ timeout case tự đặt bound.
  - `tunnel_event(...)`: lấy event `tunnel_open`/`tunnel_rejected` thật của gateway, có `setupMs`, lọc theo `trace` khi cần; `racing`/`control_limits` đo `setupMs` thay vì elapsed phía client.
  - `racing`: thay `time.sleep(.25)` bằng chờ `routes` hết `cooldown`, chờ `half_open` xuất hiện rồi mới bắn 3 caller còn lại; chờ member `ready` trước call cuối; pha half-open giữ `connectMs=4000/setupBudgetMs=5000` để probe còn in-flight khi các caller tới (cửa sổ test đúng là "khi probe half-open đang chạy"), sau đó trả lại `connectMs=1000/setupBudgetMs=2000`.
  - `control_limits`: baseline xác định route được dùng từ `tunnel_open.proxy` (không dựa vào `accepted` đếm socket), chờ member probe xong; gắn `X-AnyDrip-Trace` duy nhất cho từng call để lọc event/`tunnel_open` đúng request; giữ backup dial bằng `backupDelayMs=10000` khi lấy baseline để turn round-robin tiếp theo là route bị bẻ; kiểm fallback đúng bằng `opened["proxy"] == healthy_url`; bỏ assert `healthy.accepted` (dễ nhiễu bởi probe nền) và thay bằng sự kiện/telemetry của request.
- Code sản phẩm: **không sửa**. Trace thêm của ANYD-6 ở `curl_loop.cpp`/`dialer.cpp` chỉ để chẩn đoán, đã revert về HEAD; `components/network/src/tunnel/*` giữ nguyên.

### Bằng chứng trước (test gốc HEAD, cùng build)

Tải nền: 8 process CPU + 2 process quét loopback port (python `load.py 8 2`) trên máy 8 core.
- `gateway.py` queueing: 7 pass / **2 fail** trên 9 vòng; fail vì timestamps tại fixture nén, ví dụ `[10329.531, 10330.093, 10330.093]`.
- `gateway.py` live_reconfiguration: 9/9 pass trong lần đo này (vẫn là đo arrival tại fixture nên phụ thuộc thời gian).
- `proxy_relay.py` racing: 2 pass / **10 fail** trên 12 vòng, fail `"stalled route races a healthy SOCKS route"` (budget 300ms quá ngắn dưới tải).
- `proxy_relay.py` control_limits: 0 pass / **4 fail** trên 4 vòng: `"baseline turn"` (2), `"first session established"` (2).

### Bằng chứng sau (bản cuối)

- `ctest --test-dir out/release --output-on-failure`: **10/10 pass** (62.64s; providers 26.03s, proxy_relay 28.33s).
- Tải vừa `load.py 8 2`:
  - `gateway.py` full (queueing + live_reconfiguration + còn lại): **4/4 pass** bản cuối; trước đó cùng logic 9/9 pass.
  - `racing`: **4/4 pass** bản cuối (và 6/6 bản TRƯỚC khi thêm trace cho control_limits; thay đổi trace không đổi logic racing); 6/6 pass trước đó.
  - `control_limits`: **2/2 pass** bản cuối; 1/1 idle pass.
- Tải nặng ngoài mẫu `load.py 16 4` (16 CPU + 4 quét loopback, quá tải ~2.5x trên 8 core):
  - `racing` (sau khi giữ pha half-open đủ lâu): **6/6 pass**.
  - `control_limits` sau sửa baseline bằng `tunnel_open`/trace: các vòng **4/4 + 6/6 + 2/2 pass**; có 1 lần duy nhất (1/18 vòng) fail `"attempt cap counts distinct candidate dials"` trước khi thêm trace cho baseline, không tái hiện sau đó (xem Việc còn lại).
- Ngoài mẫu tham số (gateway): `gapMs=120`, `maxPerSecond=3`, tải 16 CPU + 4 quét: **6/6 pass** (`oos_gateway.py`: min dispatch gap ≥115ms, 4 dispatch cuối trải >950ms với rps=3).

### Việc còn lại

- Nhánh local `story/fix-flaky-integration-tests` vẫn đang được worktree ANYD-6 giữ (không đụng worktree đó), nên commit của tôi nằm trên detached HEAD trong worktree `jam_01MAYDDW0KKBX8V1FBK9AD67EE`; đã push lên `origin/story/fix-flaky-integration-tests` (head `c877649`). Nếu cần merge/PR hãy dùng remote branch này.
- Quan sát ngoài phạm vi đề bài: chạy full `proxy_relay.py` dưới tải rất nặng (16 CPU + 4 quét + nhiều bản song song) còn fail ở phần `managed`: `lease_revocation` (`"revoked in-progress CONNECT never admits subscriber"`, `"revoked in-progress setup sends no POST"`) và `warm_pools` (`"zero warm capacity does not spin or dial"`). Đây là race giữa thời điểm `proxies block` và lease resolution/probe, không phải `racing`/`control_limits`; nên có việc riêng nếu Captain muốn ổn định toàn bộ file dưới tải cực đoan.
- `tests/lab/harness.py` vẫn còn phần `run()` theo schema cũ (ANYD-9 đã ghi, không thuộc phạm vi sửa lần này).

## PR

- Chưa mở PR (brief không yêu cầu); nhánh `story/fix-flaky-integration-tests` đã push lên `origin` (head `c877649`; commit `7abcce9` + `c877649`).
- File sửa: `tests/integration/gateway.py`, `tests/integration/proxy_relay.py`, `tests/lab/harness.py`. Không sửa code sản phẩm; không đụng live (gateway/router đang chạy), không đụng worktree/thread khác.

## Needs

- Không có blocker. Captain có thể xem xét mở PR từ `origin/story/fix-flaky-integration-tests` hoặc giao việc riêng cho `managed`/`lease_revocation` + `warm_pools` nếu muốn full `proxy_relay.py` ổn định dưới tải cực đoan.
- Báo cáo này cũng được chép tại `~/.capy/artifacts/captain-anydrip-305/reports/ANYD-10.md`; script/bằng chứng ở `C:/Users/Admin/.capy/work/anydrip-10/` (`load.py`, `stress.py`, `stress_orig.py`, `stress_gw_orig.py`, `oos_gateway.py`, `*.out`).

## Cost

- Không dùng dịch vụ trả phí/tài khoản. Thời gian máy chủ yếu build (~287s lần đầu), các vòng stress/acceptance dưới tải và `ctest` (62–64s/lần). Không deploy, không tạo tài khoản, không thay đổi cài đặt SERVER.

## Lesson

- Test hiệu năng/gap/rate phải đo tại nơi thực thi hợp đồng (event/trace của gateway), không đo timestamp arrival ở fixture Python — dưới tải CPU fixture có thể trễ và làm mốc bị nén theo chiều ngược lại.
- Với proxy Python dưới tải, bound setup 300–350ms là quá sát; dùng `setupMs` do gateway ghi nhận từ `tunnel_open`/`tunnel_rejected` và bound đủ headroom, đồng thời đồng bộ theo trạng thái thật (`cooldown`, `half_open`, member `ready`) thay vì `sleep`.
- Cửa sổ "concurrent half-open" phải giữ probe in-flight đủ lâu (không phụ thuộc cooldown 100ms); nếu không, caller đến muộn hợp lệ sẽ tạo attempt thứ hai và làm test sai.
- Trace id (`X-AnyDrip-Trace`) đi xuyên bridge → 9Router → tunnel event, nên có thể lọc đúng event của một call và tránh nhiễu từ probe nền.
- Khi test giao thức với fixture nhiều luồng, đừng dùng số socket `accepted` làm bằng chứng chính: probe/health check nền có thể tăng counter ngoài request đang đo. Dùng event/telemetry gắn trace hoặc trạng thái tunnel.
