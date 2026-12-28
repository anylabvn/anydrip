# ANYD-5 — Audit-run: build + chạy thật origin/main, lỗi tái hiện được

## Outcome

- Nhánh `story/audit-run` tạo từ `origin/main` `d133420af3ef9925d4c8ca866fe01b530a51c4b1` (không có commit mới hơn).
- Build Release từ nguồn OK; `ctest` 10/10 pass (61.43s).
- Chạy thật sản phẩm bằng cổng/state riêng: gateway `127.0.0.1:21148` (input) / `21150` (admin/console/bridge), 9Router 0.6.5 riêng `127.0.0.1:21128` (DATA_DIR riêng dưới `C:/Users/Admin/.capy/work/anydrip-305-a/state/router/...`), state `C:/Users/Admin/.capy/work/anydrip-305-a/state`. Không đụng live (20128/20129/20130/20148/20150/20240) hay worktree ANYD-3.
- Kiểm thật: console (browser thật, 23 trang × 1366/1920 × sáng/tối, tab/nút/form/dialog), control API, input relay (stream/non-stream, lỗi, retry, queue, cancel, deadline), fleet/member/proxy (tạo, đổi count, pause/resume, rename, xóa, block/allow, thay member), 9Router (provider node, bridge, auth, header stripping), restart (gateway, 9Router, supervisor, autoRestart), secrets.
- Tìm được **10 lỗi/khoảng trống tái hiện được** (5 lỗi sản phẩm mức trung bình–cao, 2 lỗi vận hành/UI, 1 lỗi thấp UI, 1 lệch contract, 1 nhóm test/tài liệu stale). Không sửa code sản phẩm.
- Báo cáo + script audit commit trên `story/audit-run`; push lên origin (nếu quyền cho phép).

## Build & ctest (thật)

```text
python scripts/deps.py                                  # 9.3s, checksum OK
cmake -S . -B out/release -G Ninja -DCMAKE_BUILD_TYPE=Release   # 21.1s
cmake --build out/release                               # 570.6s, anydrip.exe 8,876,279 bytes
ctest --test-dir out/release --output-on-failure        # 10/10 passed, 61.43s
```

- `ctest`: architecture, settings_usage, settings, storage, control, proxy_endpoint, unit, integration (7.24s), providers (26.70s), proxy_relay (21.88s) — tất cả Passed.
- `cmake --build out/release` lần lại: `ninja: no work to do.`

## Cách chạy

- Work dir: `C:/Users/Admin/.capy/work/anydrip-305-a/` (state, log, fixtures, script audit, evidence, shots).
- Supervisor: `ANYDRIP_HOME=C:/Users/Admin/.capy/work/anydrip-305-a/state`, `ANYDRIP_BIN=<worktree>/out/release/anydrip.exe`, `ANYDRIP_HEADLESS=1`, `ANYDRIP_KEY_LAB=audit-key-305`; `state/runtime.json` đặt `system.gatewayPort=21148`, `system.adminPort=21150`, `system.routerPort=21128`, `system.listen=127.0.0.1`, `openBrowser=false`, `autoUpdate=false`, `updateCheckHours=0`.
- 9Router 0.6.5: supervisor tự tải release pinned `0.6.5` (integrity khớp `config/release.json`) vào `state/releases/0.6.5`, chạy `custom-server.js` với `DATA_DIR`/`APPDATA`/`HOME`/`USERPROFILE` = `state/router/<uuid>` — không dùng `%APPDATA%/9router` của live. Đăng nhập quản trị qua `POST /control {"op":"runtime","action":"connect","password":"anydrip-audit-305"}` (lần đầu đặt mật khẩu).
- Fixture loopback (riêng, ngoài repo): upstream `127.0.0.1:21300`, proxy `21301–21303`, list source `21304`, control `21305`, proxy phụ `21306`; script `reports/audit-305/fixtures.py`.
- Fleet thử: `Fleet`, count 3, upstream `http://127.0.0.1:21300/v1`, `ANYDRIP_KEY_LAB`, model `org/model/slash`, proxy `exclusive`/`http`; 9Router inference key tạo qua `/api/keys`.

## Lỗi tái hiện được

### F1 — [CAO] Đổi tên nhóm provider để lại provider/node mồ côi trong 9Router; xóa nhóm không xóa provider cũ

- **Bước tái hiện**:
  1. Tạo fleet `TempFleet` count 1 → ready. 9Router có node/connection `TempFleet`.
  2. `POST /control {"op":"fleets","action":"save","fleet":{...,"name":"TempFleet2"}}` → chờ 3s.
  3. `POST /control {"op":"fleets","action":"remove","id":"<TempFleet id>"}` → chờ 3s.
  4. Đọc `/api/providers`, `/api/provider-nodes` của 9Router.
  5. Lặp lại với fleet chính: `Fleet` → `FleetRenamed` → `Fleet`; gửi request model `FleetRenamed/org/model/slash`.
- **Mong đợi**: mỗi fleet chỉ có đúng một provider/node trong 9Router; đổi tên cập nhật/thay provider cũ; xóa fleet xóa provider của fleet.
- **Thực tế**: sau rename có thêm node/connection mới, node/connection cũ vẫn active; sau remove chỉ provider theo tên hiện tại bị xóa, provider cũ còn nguyên. Sau `Fleet → FleetRenamed → Fleet`, 9Router còn 3 connection active: `Fleet`, `FleetRenamed`, `TempFleet` (2 cái sau mồ côi). Request model `FleetRenamed/org/model/slash` vẫn trả **200** qua cùng bridge. Console/problems không báo gì (`problems: []`).
- **Bằng chứng**:
  ```text
  9router after rename: connections [('Fleet','0cb83153'),('FleetRenamed','6e19d5b7'),('TempFleet','e4991c7d'),('TempFleet2','9e59090a')]
  9router after remove: connections [('Fleet','0cb83153'),('FleetRenamed','6e19d5b7'),('TempFleet','e4991c7d')]
  POST /v1/chat/completions model=FleetRenamed/org/model/slash -> 200 {"choices":[{"message":{"content":"ok"}}]}
  ```
  Snapshot: `evidence/9router-providers.json`, `evidence/9router-nodes.json`; ảnh `shots-data/requests-1366-light.png` có dòng model `FleetRenamed/org/mode...`, provider `FleetRenamed`.
- **File:line**: `components/control/src/fleet/planner.cpp:7-12` (`resourceFor` dùng `fleet.name`), `components/integrations/src/resources.cpp:59-69` (`ownRow` khớp id+name hoặc name), `:83-133` (`planResource` tạo node/connection mới khi tên đổi, không xóa cái cũ), `:135-152` (`planRemoval` chỉ xóa theo tên hiện tại).

### F2 — [CAO] Cấu hình `system.*` của supervisor không đồng bộ với gateway: console hiển thị sai và lưu bị bỏ qua im lặng

- **Bước tái hiện**:
  1. `state/runtime.json` có `system.routerPort=21128`, `system.openBrowser=false`, `system.updateCheckHours=0`, `system.autoRestart=false` (giá trị supervisor thực dùng).
  2. `POST /control {"op":"settings"}` → gateway trả `system.routerPort=20129`, `system.openBrowser=true`, `system.updateCheckHours=24`, `system.autoRestart=true`.
  3. Mở console `#system` → pane "Thông số liên quan" hiện: Cổng của 9Router **20129**, Mở trang quản trị khi khởi động **Bật**, Tự chạy lại khi bị dừng đột ngột **Bật**, Chu kỳ tìm bản 9Router mới **24 giờ (1 ngày)**. `#system/config` hiện `system.routerPort=20129`, `system.autoRestart=on`.
  4. Gọi `POST /control {"op":"settings","values":{"system.autoRestart":true}}` → trả 200, không có `runtime` trong reply; `runtime.json` vẫn `autoRestart=false` (vì gateway đã coi là `true` từ trước nên `managerKeys` không thấy thay đổi). Đổi `false` rồi `true` thì supervisor mới nhận `true`.
- **Mong đợi**: console hiển thị đúng giá trị supervisor đang dùng; lưu giá trị mới phải tới supervisor.
- **Thực tế**: giá trị mặc định cũ của gateway bị hiển thị như đang dùng; sửa về đúng giá trị mặc định cũ đó bị bỏ qua im lặng (200, không lỗi).
- **Bằng chứng**:
  ```text
  runtime settings: {'system.routerPort': 21128, 'system.autoRestart': False, 'system.openBrowser': False, 'system.updateCheckHours': 0}
  gateway settings: {'system.routerPort': 20129, 'system.autoRestart': True, 'system.openBrowser': True, 'system.updateCheckHours': 24}
  settings set true -> 200 runtime in reply: False; supervisor autoRestart after set true: False
  supervisor autoRestart after set false->true: True
  ```
  Ảnh: `shots/system-settings-wrong.png`, `shots/system-config-wrong.png`; `evidence/settings.json`, `evidence/runtime-status.json`.
- **File:line**: `apps/supervisor/gateway-process.mjs:39-66` (chỉ truyền `--port/--admin/--router`, không đồng bộ `system.*`), `apps/gateway/arguments.cpp:11-15` (`--router` không map vào `system.routerPort`), `apps/gateway/main.cpp:38-40`, `components/control/src/ops/settings.cpp:12-20` (`managerKeys` so sánh giá trị cũ/mới của gateway), `apps/console/pages/shared.js` (`settingsPane` đọc `draft.saved`).

### F3 — [CAO] Request non-stream không có trường `stream` bị 502 `empty_stream`

- **Bước tái hiện**:
  1. `POST http://127.0.0.1:21148/v1/chat/completions` body `{"model":"Fleet/org/model/slash","messages":[{"role":"user","content":"nostream-gateway-2"}]}` (không có `stream`).
  2. So sánh với body có `"stream": false`; và gọi trực tiếp 9Router `21128` cùng body không `stream`.
- **Mong đợi**: theo OpenAI, `stream` mặc định `false` → trả 200 JSON như `"stream": false`.
- **Thực tế**: gateway trả **502** `{"error":{"message":"empty_stream","type":"gateway_error"},"request_id":"2c69190dde7fdd81422ba51adbab3ef2"}`; trace retry 3 lần (attempt 3, 1126ms), mỗi lần output forward OK. Gọi trực tiếp 9Router trả 200 `content-type: text/event-stream` với body `JSON + "data: [DONE]\n\n"`; gateway coi là SSE, parser không có event hợp lệ → `empty_stream`. Với `"stream": false` gateway trả 200 JSON.
- **Bằng chứng**:
  ```text
  direct 9Router (no stream field): 200 text/event-stream {"id":"chatcmpl_lab",...}data: [DONE]
  gateway (no stream field): 502 {"error":{"message":"empty_stream","type":"gateway_error"},"request_id":"2c69190dde7fdd81422ba51adbab3ef2"}
  gateway (stream:false): 200 {"id":"chatcmpl_lab",...}
  trace 2c69190d...: input request error empty_stream attempt=3 ms=1126; router attempt error empty_stream attempt=1/2/3; output forward ok
  ```
- **File:line**: `components/gateway/src/exchange.cpp:16-18` (phân loại SSE theo `content-type`), `components/gateway/src/inspect/sse_events.cpp:164-172` (`finish` trả `empty_stream` khi `!valid`), `components/gateway/src/input/completion.cpp:22-24`.

### F4 — [CAO] 401 refusal của một member khóa circuit provider 120s, member khác không phục vụ; không có proxy dự phòng thì fleet kẹt `degraded/auth_failed`

- **Bước tái hiện**:
  1. Fleet `Fleet` count 3, 3 proxy (không dư), `onRefusal` mặc định `replace`.
  2. Gửi request có upstream trả 401 (fixture `body.status=401`).
  3. Ngay sau đó gửi request bình thường; đọc `monitor` (`router.circuits`), `fleets`, `proxies`.
  4. Thêm proxy thứ 4 (`127.0.0.1:21306`) rồi lặp lại 401.
- **Mong đợi** (contract mục 3/6): 401/403/429 là refusal, không phải hỏng; member bị từ chối được thay nguyên (identity + proxy mới); phần còn lại của pool vẫn phục vụ; không có proxy dùng được thì member cũ rời rotation và fleet báo `supplying`.
- **Thực tế**:
  - Request 401 → client nhận **503** sau ~3s kèm `Retry-After: 120` (9Router 0.6.5 bọc 401 thành 503 + Retry-After 120; `/api/providers` của 9Router ghi `errorCode: 401`, `modelLock_org/model/slash` tới +2 phút).
  - Request kế tiếp → **503 `circuit_open` trong 0.000s**; `monitor.router.circuits = [{blockedMs: 119994, scope: "provider:Fleet", status: 503}]`; 2 member còn lại `ready` nhưng không được phục vụ.
  - Fleet `degraded 2/3`, reason `auth_failed` ("Kiểm tra khoá trong ANYDRIP_KEY_LAB..."), member `auth` không được thay; `supply`: `usable=3, demand=3, deficit=0` (proxy đang gắn member bị từ chối vẫn tính usable) nên supply không tìm thêm proxy.
  - Khi có proxy thứ 4 trống: member bị từ chối được thay nguyên (`69ccc7a4 → 1a51f8cf`, identity + proxy mới) — cơ chế thay hoạt động nếu có proxy trống.
- **Bằng chứng**:
  ```text
  401 request -> 503 3.06s retry-after=120
  next request -> 503 0.000s {"error":{"message":"circuit_open","type":"gateway_error"},"request_id":"8d852350..."}
  circuits after: [{'blockedMs': 119994, 'scope': 'provider:Fleet', 'status': 503}]
  fleet: degraded 2 / 3 reason auth_failed; members: [('ready','','21301'),('ready','','21303'),('auth','auth','21302')]
  supply: total 3 usable 3 demand 3 deficit 0
  ```
  Trace: `d8f26166d5f82ffce8c541abb82f5454` (401), `525d589600cb68d1a8ad5c5d1c46a11` (429), `c390c97733f67a0c8cdf6d5bb02c6abe` (circuit_open).
- **File:line**: `components/gateway/src/input/completion.cpp:52-58` (503 + Retry-After đặt `circuit.blocked`), `components/gateway/src/input/scheduler.cpp:99-104` (`circuit_open` khi block ≥ queue budget), `components/control/src/fleet/replacement.cpp:371-387` (`freeProxy` bắt buộc), `components/control/src/fleet/binding.cpp:30-42` (`proxyNeed = activeMembers`), `components/proxy/src/supply.cpp:187-192` (`deficit = demand - usable`), `components/control/src/fleet/status.cpp:49-55` (`auth_failed`).
- **Ghi chú**: 9Router 0.6.5 tự khóa connection/model 2 phút sau 401; input relay phản chiếu thành circuit provider 120s. Hệ quả là "phần còn lại của pool vẫn phục vụ" không đạt trên thực tế.

### F5 — [TRUNG BÌNH] Khởi động lại supervisor mất session quản trị 9Router; fleet bị `blocked 0/3` đến khi đăng nhập lại

- **Bước tái hiện**: kill supervisor tree (`taskkill /F /T /PID <supervisor>`), chạy lại cùng state; không gọi `runtime connect`; đọc `monitor`, `fleets`; gửi request; sau đó `runtime connect` với mật khẩu cũ.
- **Mong đợi**: khởi động lại tiếp tục đúng chỗ (contract: reconciler sống qua restart; fleet không bị chặn).
- **Thực tế**: sau restart `router.authenticated=false`, `problems` có 2 lỗi "9Router yêu cầu đăng nhập quản trị."; fleet `blocked 0/3` reason `router_unauthorized`; request qua bridge vẫn 200; sau khi đăng nhập lại fleet `ready 3/3`, `problems=[]`. Session chỉ giữ trong bộ nhớ supervisor (`session = ""` khi start); mỗi lần restart/crash đều phải đăng nhập lại.
- **Bằng chứng**:
  ```text
  router: {'reachable': True, 'authenticated': False, 'version': None}
  problems: [{"area":"fleet","message":"Fleet: 9Router yêu cầu đăng nhập quản trị.","severity":"error"},{"area":"router",...}]
  fleet: blocked 0 / 3 reason {'code': 'router_unauthorized', ...}
  request while fleet blocked (no login): 200
  login: 200 -> fleet after login: ready 3 / 3, problems []
  ```
  Events: `observe_failed 9Router trả HTTP 401 cho GET provider-nodes`.
- **File:line**: `apps/supervisor/runtime.mjs:11-16` (`session` trong bộ nhớ), `apps/supervisor/start.mjs` (bootstrap secret mới mỗi lần chạy), `apps/supervisor/router-process.mjs:82-101` (connect cần mật khẩu; `setupNeeded=false` sau lần đầu).

### F6 — [TRUNG BÌNH] Polling trạng thái runtime khi supervisor bận trả 400 `runtime_busy`; console hiện dải lỗi đỏ và log console error

- **Bước tái hiện**: mở `#system`, bấm "Khởi động lại 9Router" (hoặc Dừng/Chạy); trong lúc thao tác chạy (~4–10s), trang poll `runtime status` mỗi 3s.
- **Mong đợi**: poll trạng thái vẫn trả trạng thái hiện tại (hoặc console không coi `busy` là lỗi).
- **Thực tế**: gateway trả **400** `{"error":"runtime_busy","message":"Đang có thao tác hệ thống khác."}`; console hiện dải đỏ `Không đọc được trạng thái 9Router: Đang có thao tác hệ thống khác.` và log `Failed to load resource: the server responded with a status of 400 (Error)` (2–5 lần mỗi thao tác).
- **Bằng chứng**:
  ```text
  (0, 'Không đọc được trạng thái 9Router: Đang có thao tác hệ thống khác.', ...)
  (1..3, same)
  (4, '', ...)
  console errors: ['Failed to load resource: ... 400 (Error)', '... 400 (Error)']
  ```
- **File:line**: `components/control/src/ops/runtime.cpp:41-42` (`managerBusy` chặn cả `action=status`), `apps/supervisor/runtime.mjs:96` (`busy` chặn cả `status`), `apps/console/pages/system.js:80-84` (catch hiện fault).

### F7 — [TRUNG BÌNH] `system.startTimeoutSec=15` quá ngắn cho cold start 9Router trên máy đang tải; supervisor thoát với "Startup health check failed"

- **Bước tái hiện**: chạy `python tests/integration/fleet_runtime_replace.py out/release/anydrip.exe --release <release>` khi máy đang tải (browser audit + nhiều node process) — 2/2 lần fail ở `Lab.start` với `timeout waiting for supervisor running`; `supervisor.log` trong state tạm: `Startup health check failed 51231` / `54332`. Đo cold start 9Router (DATA_DIR mới, chờ `/api/settings` trả lời lần đầu): **48.56s** lúc tải, **6.55s** lúc rảnh. Khi rảnh, cùng test pass trong 27.4s.
- **Mong đợi**: supervisor chờ đủ lâu hoặc retry; app khởi động được trên máy chậm/đang tải.
- **Thực tế**: `ready()` hết 15s → kill 9Router con → `start.mjs` in `Startup health check failed <port>` và `shutdown(1)`; toàn bộ app không lên.
- **Bằng chứng**: `evidence-startup-timeout.log` (`Startup health check failed 54332`, `51231`), `fleet_runtime_replace.log`, `fleet_runtime_replace2.log`, `fleet_runtime_replace3.log` (pass khi rảnh), `time_router.py` (48.56s / 6.55s).
- **File:line**: `apps/supervisor/router-process.mjs:56-58` (`ready(..., startTimeoutSec*1000)`), `apps/supervisor/child-process.mjs:20-38` (`ready` throw), `apps/supervisor/start.mjs:78-81` (catch → `shutdown(1)`), `config/settings.schema.json:1792-1803` (default 15).

### F8 — [THẤP] Form tạo nhóm trong console không kiểm tra quy tắc tên như server

- **Bước tái hiện**: `#fleets/new`, nhập tên `UI Fleet` (hoặc `Nhóm chính`), các trường khác hợp lệ, bấm "Tạo nhóm".
- **Mong đợi**: client báo lỗi tại trường tên (hoặc gợi ý rõ không dùng khoảng trắng/tiếng Việt).
- **Thực tế**: client chỉ kiểm tra rỗng; gửi lên server → **400** `invalid_fleet` field `name`: "Tên nhóm provider chỉ gồm chữ, số, dấu gạch, dấu chấm; tối đa 160 ký tự."; console log 400; lỗi hiện trên trường. Tên `UIFleet` tạo/xóa bình thường.
- **Bằng chứng**: output `RESP 400 ... {"action":"save","fleet":{"name":"UI Fleet",...}}`; ảnh `shots/fleet-new-fail.png`.
- **File:line**: `apps/console/pages/fleet-form.js:126-129` (`check()` chỉ `!value.name`), `components/control/src/fleet/model.cpp:206-208` (`idChars + "."`).

### F9 — [THẤP] Admin API `router {action:"combos"}` trả `invalid_request` dù contract liệt kê

- **Bước tái hiện**: `POST /control {"op":"router","action":"combos"}`.
- **Mong đợi**: contract mục 2 liệt kê `router {action:status/models/combos/providers}`.
- **Thực tế**: **400** `{"error":"invalid_request","message":"Thao tác 9Router không được hỗ trợ."}`; code chỉ hỗ trợ `status/providers/models`.
- **Bằng chứng**: output `router combos 400 ...`.
- **File:line**: `components/integrations/src/view.cpp:44-55`, `plans/261225-1343-goal-driven-rewrite/contract.md:68`.

### F10 — [THẤP — test/tài liệu] Các lệnh kiểm chứng trong README lỗi/stale

- `python tests/integration/provider_runtime.py out/release/anydrip.exe --release <release>` → `ImportError: cannot import name 'ROOT' from 'providers'` (`provider_runtime.py:20` import `ROOT, apply, profile, profiles, save, seed, free` nhưng `providers.py` không còn các symbol này).
- `python tests/lab/harness.py out/release/anydrip.exe tests/lab/scenarios/recovery.json --report ...` → `AssertionError: {'values': {...}}` (harness chờ `result.get("ok")` và dùng khóa cũ `retries/backoffMs/mode/active/deadlineMs`; settings op hiện trả `{values}` và khóa mới `router.retries`...).
- `python tests/integration/managed.py` → `FileNotFoundError: dist/AnyDrip/AnyDrip.exe` (đã ghi là giới hạn trong `docs/architecture.md:199-200`, README vẫn liệt kê).
- `python tests/integration/fleet_runtime.py out/release/anydrip.exe` không có `--release` → thiếu `state/releases/0.6.5` trong repo; có `--release` thì PASS.
- **Bằng chứng**: `provider_runtime.log`, output lab harness, output managed.py.

## Việc đã kiểm và đạt

- `tests/integration/fleet_runtime.py` (real 9Router 0.6.5, 5 member, identity/proxy riêng, failover, stream, trace, no secrets): **PASS**.
- `tests/integration/fleet_runtime_replace.py` (real 9Router, 429/401 stall, dead proxy replace whole, one provider kept): **PASS** khi máy rảnh (27.4s).
- `tests/console/browser_check.py` (bản copy trỏ fixture riêng cổng 21240, không đụng fixture live 20240): **59 checks passed, no browser errors**.
- Console thật (gateway 21150): 23 trang × 1366×768/1920×1080 × sáng/tối, cả state rỗng và có dữ liệu: **0 console error, 0 pageerror, 0 request fail, 0 layout overflow**. Đã bấm tab/nút/form/dialog: overview (5 pill, 6 thẻ, 5 mục gập, layout 1–4 khung, theme, menu cấu hình), input/router/output/supply/fleets config (search, sửa/hoàn tác/ghi/reset), requests (tab + search + mở trace), charts (5/15/60, pause/resume, xuất CSV), fleets (tạo/xóa/sửa/pause/resume/retry, member help), optimize (calculator, đưa vào bản sửa, bỏ thay đổi), inventory (lọc, chặn/cho phép, thêm proxy dialog), sources (thêm/tải/xóa), trace, events (tab mức, chi tiết), config (search không dấu, lọc khác mặc định, sửa/hoàn tác), presets (lưu, so sánh JSON, áp dụng, xóa), system (tìm bản mới, khởi động lại/dừng/chạy 9Router, đăng nhập dialog, khởi động lại AnyDrip), topbar (đổi kết nối, tạm dừng nhận, dừng nhanh/chạy tiếp).
- Input relay: stream (first token 0.03s, tổng 2.03s, `[DONE]`), non-stream `stream:false` 200 JSON, queue (`maxActive=1`: active=1/queued=1, cả hai 200), `queue cancel` → 499, pause/resume, `queueWaitMs=1000` → 504 `queue_timeout` 1.02s, `deadlineMs=1500` → 504 `deadline` 1.51s, client disconnect giữa stream bằng raw socket đóng → giải phóng slot/tunnel ngay (<1s), 9Router down → 502 `connect` sau 1.08s (2 retry) rồi tự phục hồi 200 khi bật lại.
- Fleet/member/proxy: tạo fleet 3 member ready; pause/resume; count 3→2→3 giữ nguyên identity/proxy member cũ, member mới có identity/proxy riêng; block proxy 21306 → member rebind sang 21302 trong ~1s, fleet vẫn ready 3/3; allow lại → usable; source fetch cập nhật yield; validation trả đúng field (`name`, `count`, `upstream.baseUrl`, `upstream.keyEnv`, `upstream.apiType`, `proxy.mode`, `recovery.*`, trùng tên).
- 9Router: một provider/node cho fleet, `baseUrl=http://127.0.0.1:21150/bridge/<fleetId>/v1`, không combo; bridge không auth/sai auth/fleet lạ → 403 `unauthorized` (fail closed); header `X-AnyDrip-*` giả từ client bị strip, upstream nhận identity thật của member + `Authorization: Bearer audit-key-305`; không lộ key/prompt/clientId/machineId trong events/monitor/trace (500 event + 5 trace kiểm).
- Restart: `runtime restartGateway` giữ session 9Router + state; `runtime stop/start` 9Router giữ provider/key/session (JWT secret trong DATA_DIR); supervisor `autoRestart` hoạt động khi bật (kill gateway → tự lên lại sau 3s, session giữ); `runtime connect` sau restart khôi phục fleet ready.
- Secrets: không thấy key/prompt/identity trong events/monitor/trace.

## Việc còn lại

- Sửa các lỗi F1–F9 (ưu tiên F1, F2, F3, F4) — không thuộc phạm vi audit-run (không sửa code sản phẩm).
- Cập nhật test/tài liệu stale (F10): `provider_runtime.py`, `tests/lab/harness.py`, `managed.py`, README.
- Chưa kiểm: `real_chain.py --count 5` (cần public proxy sống), refusal streak > 1 / `refusalStreakBeforeStop` / `maxReplacementsPerHour` trên 9Router thật, cập nhật/rollback release 9Router thật (chỉ kiểm qua fixture browser_check), TLS/proxy công cộng.
- Dọn tiến trình audit của tôi sau khi Captain đọc xong (supervisor PID trong `C:/Users/Admin/.capy/work/anydrip-305-a/supervisor.pid`, fixtures PID trong `fixtures.pid`, `proxy4.pid`, fixture console `fixture-console.pid`); không đụng live.

## Bài học

- 9Router 0.6.5 bọc 401/429/503 của upstream thành 503 + `Retry-After` (401 → 120s, 429 → 2s, 503 → 30s) và tự khóa connection/model; mọi thứ phía sau 9Router (input relay) phải hiểu điều này, nếu không sẽ biến refusal của một member thành circuit provider toàn fleet.
- Với một provider/fleet trong 9Router, đổi tên fleet phải xử lý provider cũ (xóa/đổi tên) chứ không chỉ tạo theo tên mới; `ownRow`/`planRemoval` theo tên hiện tại bỏ sót provider cũ.
- Giá trị `system.*` do supervisor sở hữu phải được đồng bộ một chiều xuống gateway lúc start (hoặc console đọc từ runtime status), nếu không sẽ vừa hiển thị sai vừa nuốt thay đổi trùng giá trị cũ.
- `startTimeoutSec=15` quá sát cho cold start 9Router trên máy đang tải (đo 48.6s); test dùng supervisor nên fail oan khi máy bận — cần timeout rộng hơn hoặc retry.
- Khi test client disconnect bằng Python `http.client`, phải đóng cả response (`r.close()`) chứ không chỉ `conn.close()`, nếu không socket vẫn mở và test sẽ đo nhầm write timeout 30s của gateway.
- Không nên tin `at` của span trong bảng events là thời điểm ghi: span ghi `at = epoch() - ms` (thời điểm bắt đầu), nên thời điểm finish phải suy từ `at + ms` hoặc event không phải span.
