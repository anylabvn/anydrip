# ANYD-7 — Sửa gốc 4 lỗi supervisor/system (F2, F5, F6, F7)

## Outcome

Đã sửa nguyên nhân gốc cả 4 lỗi F2/F5/F6/F7 trên nhánh `story/fix-supervisor-system` (tách từ `origin/main` `d133420`), không sửa `config/settings.schema.json`, không đụng file của ANYD-3/ANYD-6, không đụng live. Build Release OK; `ctest` 11/11 pass (58.03s, gồm test mới `arguments`). Đã tái hiện trước khi sửa và nghiệm thu lại bằng trường hợp ngoài mẫu với cổng/state riêng dưới `C:/Users/Admin/.capy/work/anydrip-305-c1/` (gateway 21148/21150, 9Router 21128; các state `state-f2*`, `state-f5*`, `state-f6*`, `state-f7*`).

### F2 [CAO] — `system.*` của supervisor không đồng bộ gateway

**Nguyên nhân gốc**
- `apps/supervisor/gateway-process.mjs:40-58`: supervisor chỉ truyền `--port`, `--admin`, `--listen`, `--router`, `--connections`, `--prefix`; các khóa supervisor sở hữu (`system.routerPort`, `system.openBrowser`, `system.autoRestart`, `system.autoUpdate`, `system.updateCheckHours`, `system.healthCheckSec`, `system.restartLimit`, `system.startTimeoutSec`, `system.stopTimeoutSec`, `system.drainTimeoutSec`, `system.downloadTimeoutSec`, `system.unpackTimeoutSec`, `router.apiTimeoutMs`, `system.startRouter`) không được truyền xuống gateway. Gateway hiển thị/so sánh giá trị mặc định trong DB của nó (20129/true/24/true) thay vì `runtime.json` của supervisor (21128/false/0/false).
- `apps/gateway/arguments.cpp:10-15`: `--router` chỉ vào `Options.router`, không map vào `system.routerPort`.
- `components/control/src/ops/settings.cpp:10-17`: `managerKeys` chỉ gửi khóa có giá trị gateway cũ ≠ mới. Vì gateway cũ đã là `true`/`24` (mặc định schema), lưu `system.autoRestart=true`/`system.updateCheckHours=24` (giá trị supervisor thực dùng là `false`/`0`) cho diff rỗng → không gọi manager → `runtime.json` không đổi, reply 200 im lặng.

**Cách sửa**
- `apps/supervisor/settings.mjs`: export `owned` (danh sách khóa supervisor sở hữu).
- `apps/supervisor/gateway-process.mjs`: khi spawn gateway, truyền thêm `--set KEY=JSON` cho mọi khóa trong `owned`, để gateway khởi động với đúng giá trị supervisor đang dùng; `managerKeys` so sánh đúng cũ/mới.
- `apps/gateway/arguments.cpp`: thêm option tổng quát `--set KEY=JSON` (parse JSON, từ chối key/value sai) và map URL `--router http://127.0.0.1:<port>` / `http://localhost:<port>` vào `system.routerPort` khi không có `--set system.routerPort` tường minh.
- `apps/gateway/main.cpp`: cập nhật usage `[--set KEY=JSON]`.
- `tests/unit/arguments.cpp` + `CMakeLists.txt`: unit test mới `arguments` cho `--set` (bool/int/string/rỗng), map `--router`, explicit `--set` thắng, URL remote không map, input sai bị từ chối, `launchOptions`.

**Bằng chứng trước/sau**
- Trước (`python repro_f2.py`):
  ```text
  runtime.json: {'system.routerPort': 21128, 'system.openBrowser': False, 'system.updateCheckHours': 0, 'system.autoRestart': False}
  gateway settings: {'system.routerPort': 20129, 'system.openBrowser': True, 'system.updateCheckHours': 24, 'system.autoRestart': True}
  set autoRestart=true -> 200 runtime in reply: False supervisor autoRestart after: False (before: False)
  ```
- Sau (`python repro_f2.py`):
  ```text
  runtime.json: {'system.routerPort': 21128, 'system.openBrowser': False, 'system.updateCheckHours': 0, 'system.autoRestart': False}
  gateway settings: {'system.routerPort': 21128, 'system.openBrowser': False, 'system.updateCheckHours': 0, 'system.autoRestart': False}
  set autoRestart=true -> 200 runtime in reply: True supervisor autoRestart after: True
  ```
- Ngoài mẫu (`python verify_f2.py`): bộ giá trị khác (cổng riêng, `openBrowser=true`, `updateCheckHours=7`, `autoRestart=true`, `autoUpdate=true`, `healthCheckSec=9`, `restartLimit=3`, `startTimeoutSec=21`, `stopTimeoutSec=17`, `drainTimeoutSec=8`, `downloadTimeoutSec=25`, `unpackTimeoutSec=40`, `router.apiTimeoutMs=4321`, `connections=64`); lưu khóa không restart; lưu đúng giá trị mặc định cũ của gateway (`updateCheckHours=24`, `autoRestart=true`); đổi khóa restart (`openBrowser=false`, `startRouter=false→true`); đổi `routerPort` sang cổng trống mới (9Router trả 401 trên cổng mới); restart supervisor 2 lần. Kết quả: mọi bước `synced=True`, `F2 verify PASS`.

### F5 [TRUNG BÌNH] — Restart supervisor mất session quản trị 9Router

**Nguyên nhân gốc**
- `apps/supervisor/runtime.mjs:11-16`: `session` chỉ nằm trong bộ nhớ supervisor, khởi tạo `""` mỗi lần chạy.
- `apps/supervisor/start.mjs:21,33-37`: `bootstrap` sinh mới mỗi lần chạy; `apps/supervisor/router-process.mjs:82-101`: `connect` trả cookie nhưng không có nơi lưu.
- `apps/supervisor/gateway-process.mjs:64-65`: gateway chỉ nhận `ANYDRIP_ROUTER_COOKIE` từ biến `session` trong bộ nhớ; sau restart không có cookie → 9Router trả 401 → `router.authenticated=false`, fleet `blocked 0/3` reason `router_unauthorized` đến khi đăng nhập lại.

**Cách sửa**
- `apps/supervisor/runtime.mjs`: lưu cookie session vào `state/router-session.json` bằng `atomic` (mode 0600), chỉ chấp nhận chuỗi `auth_token=...` không chứa `\r\n;`; đọc lại trong `start()` trước khi `startGateway()`; lưu sau khi `connect` thành công. Không lưu mật khẩu, không đưa session vào `status()`, log, events hay report; nếu file hỏng/không hợp lệ thì bỏ qua và coi như chưa đăng nhập.

**Bằng chứng trước/sau**
- Trước (`python repro_f5.py`, fleet 3 member thật + 9Router 0.6.5):
  ```text
  [before restart] router: {'reachable': True, 'authenticated': True, 'version': '0.6.5'} problems: [] fleet: ready 3 / 3
  [after restart 1] router: {'reachable': True, 'authenticated': False, 'version': None}
  problems: ['Fleet: 9Router yêu cầu đăng nhập quản trị.', '9Router yêu cầu đăng nhập quản trị.']
  fleet: blocked 0 / 3 reason: router_unauthorized
  connect after restart: 200 True
  [after login] fleet: ready 3 / 3
  ```
- Sau (`python verify_f5.py`): file `router-session.json` 170 bytes, cookie prefix `auth_token=`; kill đột ngột supervisor tree 2 lần liên tiếp, graceful stop/restart, `runtime restart` 9Router: tất cả `authenticated=True`, `problems=[]`, fleet `ready 3/3`; đăng nhập lại bằng mật khẩu cũ sau restart trả `200 connected`; `supervisor.log` không chứa `auth_token=`; `F5 verify PASS`.

### F6 [TRUNG BÌNH] — Poll runtime status khi supervisor bận trả 400 `runtime_busy`

**Nguyên nhân gốc**
- `components/control/src/ops/runtime.cpp:41-42`: `managerBusy.exchange(true)` chạy trước khi xét `action`, nên cả `action=status` cũng bị 400 `runtime_busy` khi có thao tác khác đang chạy.
- `apps/supervisor/runtime.mjs:94-96`: supervisor đã trả `status()` trước khi kiểm tra `busy`, nhưng gateway chặn từ trước.
- `apps/console/pages/system.js:80-84`: console poll 3s, gặp lỗi không phải offline thì hiện dải đỏ + log 400.
- Phụ: `components/control/src/context.hpp:34` chỉ có 1 thread `views`; nếu chỉ bỏ chặn `managerBusy` thì status vẫn xếp hàng sau lệnh manager dài, không trả được `busy=true` ngay.

**Cách sửa**
- `components/control/src/ops/runtime.cpp`: `action=status` không đặt/không kiểm tra `managerBusy`; chạy trên pool riêng `c.status` để trả trạng thái hiện tại ngay cả khi lệnh khác đang chạy.
- `components/control/src/context.hpp`: thêm `asio::thread_pool status{1}`.
- `components/control/src/admin.cpp`: `Admin::join()` stop/join `status` cùng `views`/`control`.
- Không sửa `apps/console/pages/system.js` (đã sửa gốc ở gateway/supervisor; console giữ nguyên).

**Bằng chứng trước/sau**
- Trước (`python repro_f6.py`): `action restart: 200 in 2.97s`; `poll during restart: 47 polls, 10 non-200; sample bad=[(0.016, 400, 'runtime_busy', None), ...]`.
- Sau (`python verify_f6.py`):
  ```text
  [restart] action=(200, 1.97...) polls=9 non200=0 slow>1s=0 max=0.016s busy_seen=True
  [stop] action=(200, 0.03...) polls=3 non200=0 slow>1s=0 max=0.016s busy_seen=False
  [start] action=(200, 1.59...) polls=8 non200=0 slow>1s=0 max=0.016s busy_seen=True
  [restartGateway] action=(200, 0.0...) polls=3 non200=0 slow>1s=0 max=0.531s busy_seen=True
  [save restart key] action=(200, 0.02...) polls=3 non200=0 slow>1s=0 max=0.532s busy_seen=True
  [save non-restart key] action=(200, 0.0...) polls=3 non200=0 slow>1s=0 max=0.000s busy_seen=False
  F6 verify PASS
  ```
- Đo riêng lúc `runtime restart`: status trả trong 0.000–0.016s với `busy=True` trong lúc chạy, `busy=False` sau khi xong.

### F7 [TRUNG BÌNH] — `system.startTimeoutSec=15` quá ngắn cho cold start 9Router trên máy tải

**Nguyên nhân gốc**
- `apps/supervisor/router-process.mjs:56-58`: gọi `ready(..., startTimeoutSec*1000)` cho `/api/settings` và `/dashboard`; hết 15s thì `ready` kill 9Router con.
- `apps/supervisor/child-process.mjs:24-39`: deadline cố định, poll 100ms, không backoff, không phân biệt child đang khởi động chậm với child chết; hết hạn `stopChild` + throw `Startup health check failed <port>`.
- `apps/supervisor/start.mjs:79-82`: catch → `shutdown(1)`, toàn bộ app không lên.
- `config/settings.schema.json:1792-1803`: default 15 (không sửa theo ràng buộc).

**Cách sửa**
- `apps/supervisor/child-process.mjs`: `ready` poll có exponential backoff 100ms → 1000ms; timeout mỗi health request 3000ms nhưng cap theo thời gian còn lại; nếu child thoát thì dừng ngay; hết deadline mới stop + throw.
- `apps/supervisor/router-process.mjs`: nhận diện cold start bằng `!existsSync(path.join(data, "configured"))` trước khi `mkdir`; cấp grace cold `min(limit*5, 120s)` (tổng 90s với default 15) và warm `min(limit*2, 60s)` (tổng 45s); dùng chung deadline cho 2 health check, check `/dashboard` có ít nhất `limit`.

**Bằng chứng trước/sau**
- Trước:
  - `startTimeoutSec=1`, rảnh (`repro_f7.py --label pre-1s --start-timeout 1`): `outcome=('exited', 1) elapsed=2.27s`, log `Startup health check failed 59375`.
  - Default 15, rảnh (`pre-idle`): ready 3.31s.
  - Default 15, 8 burner (`pre-load8`): ready 12.22s; 16 burner (`pre-load16`): ready 23.99s.
  - Default 15, 24 burner (`pre-load24`): `outcome=('exited', 1) elapsed=27.02s`, log `Startup health check failed 57505`.
  - Warm restart 9Router dưới 24 burner (`repro_f7_warm.py`): `400 in 19.69s {"error":"Startup health check failed 62026"}`.
- Sau:
  - Default 15, rảnh (`post-idle`, `post-idle2`): ready 2.76s / 2.77s.
  - Default 15, 24 burner (`post-load24`): `outcome=('ready', 200) elapsed=48.08s` (đo thời gian thật, trước đó fail).
  - Warm restart dưới 24 burner: `200 in 28.78s`.
  - `startTimeoutSec=1`, rảnh (`post-1s`): ready 5.06s (grace cold 5s + limit 1s = 6s).

### ctest & build

```text
python scripts/deps.py                                  # OK
cmake -S . -B out/release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/release                               # OK (build đầu 258.9s; incremental OK)
ctest --test-dir out/release --output-on-failure        # 11/11 passed, 58.03s
```

- Lần chạy ctest đầu tiên: 10/11, `proxy_relay` fail ở `warm_pools` (`zero warm capacity does not spin or dial`) — đây là test flaky đã biết (ANYD-6 đang sửa); chạy lại `-R proxy_relay` pass 24.31s; chạy lại toàn bộ 11/11 pass.
- Test mới: `arguments` (unit C++ cho `--set`/`--router`), pass 0.04s.

## PR

- Nhánh: `story/fix-supervisor-system`, tách từ `origin/main` `d133420`.
- Commit code: `c82f878` (`fix: sync supervisor system settings, keep router session, unblock status polls, grace cold start`); báo cáo được cập nhật trong commit kế tiếp trên cùng nhánh; đã push lên `origin/story/fix-supervisor-system`.
- Lưu ý: git trên máy tự thêm trailer `Co-authored-by: capy-ai[bot] <230910855+capy-ai[bot]@users.noreply.github.com>` vào commit (không tự thêm tay; muốn bỏ thì tắt ở Settings → Git & pull requests → You → Commit author).
- File sửa: `apps/supervisor/{child-process,gateway-process,router-process,runtime,settings}.mjs`, `apps/gateway/{arguments,main}.cpp`, `components/control/src/ops/runtime.cpp`, `components/control/src/{context.hpp,admin.cpp}`, `CMakeLists.txt`, `tests/unit/arguments.cpp` (mới), `reports/ANYD-7.md` (mới).
- Không sửa `config/settings.schema.json`, không sửa file ANYD-3/ANYD-6, không đụng live (20128/20129/20130/20148/20150/20240).

## Needs

- Captain/ANYD-3 xem xét nâng default `system.startTimeoutSec` trong `config/settings.schema.json` (hiện 15; đề xuất 60) để khớp trải nghiệm cold start trên máy chậm; code supervisor đã có grace nên default 15 vẫn chạy được (cold tới 90s, warm tới 45s).
- Session 9Router lưu trong `state/router-session.json` (cookie JWT 24h của 9Router). Hết hạn/9Router đổi secret thì người dùng đăng nhập lại; không lưu mật khẩu. Nếu muốn tự đăng nhập lại sau khi cookie hết hạn cần thiết kế lưu credential an toàn riêng.
- Ghi chú ngoài phạm vi: `system.startRouter` đổi qua settings hiện chỉ persist + restart gateway, chưa cập nhật biến `wanted` trong `apps/supervisor/runtime.mjs` (pre-existing, không thuộc F2/F5/F6/F7; chưa sửa để tránh mở rộng hành vi).
- Báo cáo này cũng được chép ra `~/.capy/artifacts/captain-anydrip-305/reports/ANYD-7.md`; script/bằng chứng thô ở `C:/Users/Admin/.capy/work/anydrip-305-c1/` (`lab.py`, `repro_f2.py`, `repro_f5.py`, `repro_f6.py`, `repro_f7.py`, `repro_f7_warm.py`, `verify_f2.py`, `verify_f5.py`, `verify_f6.py`, `result-f7-*.txt`, `state-*`).

## Cost

- Thời gian: ~1.5 giờ trên SERVER (build đầu 258.9s, ctest 58s, các lần chạy thật F2/F5/F6/F7 và load 24 burner ~48s/lần).
- Không có chi phí ngoài (không deploy, không tài khoản, không dịch vụ trả phí).

## Lesson

- Giá trị `system.*` do supervisor sở hữu phải truyền xuống gateway ngay lúc spawn (`--set KEY=JSON`), không chỉ dựa vào DB riêng của gateway; nếu không, vừa hiển thị sai vừa nuốt thay đổi trùng giá trị mặc định cũ vì `managerKeys` so sánh cũ/mới của gateway.
- Session quản trị 9Router nên lưu an toàn trong state (cookie, mode 0600, validate, không log) thay vì chỉ giữ trong RAM; cookie sống qua restart 9Router vì JWT secret nằm trong DATA_DIR.
- `action=status` là read-only, không được chặn bởi cờ busy của thao tác khác; đồng thời không được xếp sau pool 1 thread của lệnh manager dài, nếu không status vẫn bị treo dù không còn 400.
- Health check khởi động cần backoff + grace cho cold start (và warm start trên máy tải), phân biệt child chết với child đang khởi động chậm; `startTimeoutSec=15` quá sát cho cold start 9Router trên máy đang tải (đo 48s).
- Khi test bằng `fleet_lab.py`, `KEY` của `provider_fixtures` sinh ngẫu nhiên mỗi process; state tái sử dụng giữa các process sẽ không đăng nhập lại được bằng KEY mới — dùng state mới cho mỗi lần test hoặc giữ KEY cố định.
