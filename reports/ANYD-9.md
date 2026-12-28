# ANYD-9 — Sửa F9 (router combos) + F10 (test/tài liệu stale) từ audit ANYD-5

## Outcome

- Nhánh `story/fix-contract-docs-tests` tạo từ `origin/main` `d133420` (không có commit mới hơn).
- Commit code: `d0a5ff0` (`fix: router combos view and stale integration tests/docs`). Git máy tự thêm trailer `Co-authored-by: capy-ai[bot]`; không tự thêm.
- Đã sửa F9 và F10a/F10b/F10c; F10d (`tests/lab/harness.py`) không sửa (thuộc phạm vi ANYD-6), ghi ở "Việc còn lại".
- Build Release OK; `ctest` **10/10 pass** (71.19s), gồm case mới `router_views` trong `providers`.
- Chạy thật 9Router 0.6.5 (release cache `C:/Users/Admin/.capy/work/anydrip-305-a/state/releases/0.6.5`, state tạm/riêng): `provider_runtime.py` PASS, `fleet_runtime.py --release` PASS, `managed.py` báo lỗi rõ ràng khi thiếu `dist`.
- Không đụng live (20128/20129/20130/20148/20150/20240), không đụng worktree/thread khác; đã dọn tiến trình do mình mở (kể cả supervisor còn sót sau test `--serve`).

### Nguyên nhân gốc & cách sửa

**F9 — `router {action:"combos"}` trả 400 `invalid_request`**

- Nguyên nhân gốc: `components/integrations/src/view.cpp:36-51` chỉ xử lý `status`, `providers`, `models`; dòng 47 `require(action == "models", "Thao tác 9Router không được hỗ trợ.")` chặn mọi action khác. Contract `plans/261225-1343-goal-driven-rewrite/contract.md:68` liệt kê `router {action:status/models/combos/providers}`. 9Router 0.6.5 **có** API combos thật: `GET /api/combos` → `{combos:[{id,name,kind,models,createdAt,updatedAt}]}`, `POST /api/combos`, `GET/PUT/DELETE /api/combos/:id` (bằng chứng: `.next-cli-build/server/app/api/combos/route.js` và `[id]/route.js` trong release 0.6.5; DB bảng `combos`).
- Cách sửa (`components/integrations/src/view.cpp:47-54`): thêm nhánh `action == "combos"` gọi `GET combos` (hoặc `GET combos/<id>` nếu có `id`, validate bằng `remoteId`), áp dụng `clean()` như `providers` để không lộ field nhạy cảm, trả `{combos:[...]}` cho list và object combo cho single. Lỗi 9Router không kết nối/404 đi qua `RouterError` → admin trả 400 `router_failed` kèm message rõ ràng, không crash.
- Bằng chứng trước: `POST /control {"op":"router","action":"combos"}` → `400 {"error":"invalid_request","message":"Thao tác 9Router không được hỗ trợ."}` (script `C:/Users/Admin/.capy/work/anydrip-305-c2/repro_f9.py`).
- Bằng chứng sau (instance riêng 9Router 0.6.5 cổng 21128, gateway 21148/21150, state `C:/Users/Admin/.capy/work/anydrip-305-c2/state`; log `accept_f9.log`):
  ```text
  1) empty combos: (200, {'combos': []})
  2) created real combo: {'id': 'b60c2c19-...', 'name': 'accept-combo', 'kind': None, 'models': ['Fleet/org/model/slash'], ...}
  3) combos view: (200, {'combos': [{... 'name': 'accept-combo' ...}]})
  4) single combo view: (200, {... 'name': 'accept-combo' ...})
  5) invalid id: (400, {'error': 'invalid_request', 'message': 'Mã nhóm mô hình không hợp lệ.'})
  6) runtime stop: 200 {'running': False, 'managed': True}
  7) combos while 9Router down: (400, {'error': 'router_failed', 'message': 'Không kết nối được 9Router (GET combos).'})
  8) runtime start: 200 {'running': True, 'managed': True}
  9) combos after restart: (200, {'combos': [{... 'name': 'accept-combo' ...}]})
  ```
- Test mới: `tests/integration/providers.py` thêm case `router_views` (fake router): combos rỗng, list + redaction (`apiKey` bị bỏ), single, id sai → `invalid_request`, id không tồn tại → `router_failed`, router không phản hồi → `router_failed` có `GET combos` trong message. `provider_runtime.py` cũng tạo/xóa combo thật trong 9Router 0.6.5, đọc qua `router combos` list/single, và route một request model `lab-combo` qua fleet.

**F10a — `provider_runtime.py` ImportError**

- Nguyên nhân gốc: `tests/integration/provider_runtime.py:20-23` import `ROOT, apply, profile, profiles, save, seed, free` từ `providers.py`; sau fleet rewrite (`d72657c`) `providers.py` chỉ còn API fleet (`providers.py:16` import từ `provider_fixtures`), không còn các symbol này. Bản thân test cũ còn dùng mô hình profile/combo cũ và các op đã bỏ (`settings body=`, `router resource=`, `runtimeAssignments`, `change revoke/trust/approve`, `sync`, `proxy-pools`, `logs`).
- Cách sửa: viết lại `tests/integration/provider_runtime.py` theo API hiện tại (`fleet_lab.Lab` + `provider_fixtures` + admin API fleet: `settings values=`, `fleets/save`, `proxies block/allow/add`, `router action=...`, `events/monitor/trace`), giữ nguyên mục đích: real 9Router 0.6.5, loopback, không tải bản mới, không đọc database của chủ. Cụ thể:
  - `validate_release()` kiểm tra version pinned 0.6.5, receipt integrity, `package/app/server.js`, và SHA-512 của archive `9router-0.6.5.tgz` nếu có (không tải gì).
  - Một fleet count 5 exclusive (`onFailure: rebind-proxy`, `onRefusal: wait`) → 1 node/1 connection trong 9Router, 5 member 5 proxy loopback riêng, 5 identity riêng.
  - Kiểm router view thật: `providers` (1 node/1 connection, baseUrl bridge, không lộ credential), `combos` rỗng rồi tạo combo thật + route qua combo + xóa, `models` theo connection id, `status` (reachable/authenticated/version 0.6.5).
  - Probe từng member qua bridge (`X-AnyDrip-Probe`) + full-chain qua input relay/9Router + stream (first token trước khi upstream xong, `[DONE]`), kiểm identity/machine/authorization/model và chỉ proxy của member đó nhận request.
  - Block proxy của một member → member rời rotation, không chạm origin/proxy, 4 member còn lại vẫn phục vụ; `allow` → proxy usable lại; thêm proxy dự phòng → member cũ trở lại với cùng identity trên proxy mới.
  - Lưu lại cùng fleet → giữ nguyên node/connection/member/identity/proxy; kiểm events/monitor/trace không lộ key, credential, prompt, identity.
  - Giữ `--serve` (in topology và giữ đến Ctrl-C).
- Bằng chứng trước: `ImportError: cannot import name 'ROOT' from 'providers'` (`provider_runtime.py:20`).
- Bằng chứng sau: `PASS provider_runtime: real 9Router 0.6.5 provider, five exclusive members, router views, strict block/allow, stream, no secrets` (13.7s–19.2s/lần; log `C:/Users/Admin/.capy/work/anydrip-305-c2/provider_runtime.log`).

**F10b — `managed.py` FileNotFoundError khi thiếu `dist`**

- Nguyên nhân gốc: `tests/integration/managed.py:30` hardcode `ROOT / "dist" / "AnyDrip" / "AnyDrip.exe"`; `dist/` bị gitignore (`.gitignore:2`) và chỉ được tạo bởi `python scripts/package.py out/release`; thiếu dist → traceback `FileNotFoundError` từ `subprocess.Popen`. `docs/architecture.md:199-200` đã ghi managed.py vẫn theo đường packaging cũ, chưa chuyển sang mô hình fleet.
- Cách sửa: `managed.py:34-41` kiểm tra `exe.is_file()` trước khi chạy; nếu thiếu thì `sys.exit` với message rõ ràng kèm lệnh build (`python scripts/package.py out/release`) và lệnh chạy lại, không traceback; cập nhật docstring. README ghi chú cần package trước.
- Bằng chứng trước: `FileNotFoundError: [WinError 2] The system cannot find the file specified` (traceback trong `subprocess.Popen`).
- Bằng chứng sau: exit code 1, in:
  ```text
  Portable build not found: ...\dist\AnyDrip\AnyDrip.exe
  This packaging test runs the built AnyDrip.exe launcher. Build it first:
    python scripts/package.py out/release
  Then run: python tests/integration/managed.py
  ```

**F10c — README thiếu `--release` cho `fleet_runtime.py`**

- Nguyên nhân gốc: `README.md:161` ghi `python tests/integration/fleet_runtime.py out/release/anydrip.exe` không có `--release`; `fleet_runtime.py:181` mặc định `--release` là `ROOT / "state/releases/0.6.5"`, nhưng `state/` bị gitignore nên checkout mới không có → `FileNotFoundError: .../state/releases/0.6.5/receipt.json` tại `fleet_lab.py:99`.
- Cách sửa (tối thiểu, 4 dòng trong `README.md`): thêm `--release state/releases/0.6.5` cho `fleet_runtime.py`; ghi chú `managed.py` cần `python scripts/package.py out/release` trước; câu mô tả dưới bảng nói rõ `--release` (mặc định `state/releases/0.6.5`). Lưu ý: README.md đang bị ANYD-3 sửa song song; diff của tôi chỉ đúng các dòng này.
- Bằng chứng trước: `python tests/integration/fleet_runtime.py out/release/anydrip.exe` → `FileNotFoundError: ...\state\releases\0.6.5\receipt.json`.
- Bằng chứng sau: `python tests/integration/fleet_runtime.py out/release/anydrip.exe --release C:/Users/Admin/.capy/work/anydrip-305-a/state/releases/0.6.5` → `PASS fleet_runtime: one provider, five-member pool, identities, failover, stream, trace` (14.9s; log `C:/Users/Admin/.capy/work/anydrip-305-c2/fleet_runtime.log`).

### Trường hợp ngoài mẫu

- F9: combo thật tạo trong 9Router 0.6.5 riêng (không phải fixture) → `router combos` trả đúng list và single; xóa → rỗng; 9Router dừng → 400 `router_failed` rõ ràng; 9Router chạy lại → combo còn nguyên; id sai → 400 `invalid_request`; router giả lập trong `providers.py` kiểm thêm redaction, id không tồn tại, router không phản hồi.
- F10: `provider_runtime.py` chạy đủ luồng fleet thật với 9Router 0.6.5 (5 member exclusive, probe từng member, full-chain, stream, block/allow + proxy dự phòng, reapply idempotent, không lộ secret); `fleet_runtime.py` pass với `--release`; `managed.py` báo lỗi rõ ràng khi thiếu dist.

### ctest (sau khi sửa)

```text
1/10 architecture 0.42s | 2/10 settings_usage 0.33s | 3/10 settings 0.07s | 4/10 storage 0.29s
5/10 control 0.69s | 6/10 proxy_endpoint 0.09s | 7/10 unit 1.34s | 8/10 integration 7.81s
9/10 providers 39.18s (gồm router_views mới) | 10/10 proxy_relay 20.94s
100% tests passed, 0 tests failed out of 10 — Total Test time 71.19s
```

Build: `python scripts/deps.py` + `cmake -S . -B out/release -G Ninja -DCMAKE_BUILD_TYPE=Release` + `cmake --build out/release` (322.2s lần đầu; 16.5s incremental sau khi sửa `view.cpp`).

### Việc còn lại

- `tests/lab/harness.py` stale (thuộc phạm vi ANYD-6, **không sửa**): `run()` chờ `result.get("ok")` trong khi `settings` op trả `{values}`; dùng khóa cũ `retries/backoffMs/mode/active/deadlineMs` thay vì `router.retries`...; `summary` op không còn trong `table.cpp` (dùng `monitor`/`fleets`). README vẫn liệt kê lệnh harness — Captain/ANYD-6 xử lý.
- `tests/integration/managed.py` vẫn dùng admin API mô hình cũ (`sync`, `import`, `change`, `summary`, `logs`, `router resource=...`, `runtime save body={"probe":...}`); kể cả khi đã build `dist`, test sẽ fail ở các op này cho đến khi được chuyển sang mô hình fleet (đã ghi trong `docs/architecture.md:199-200`). Phần tôi sửa chỉ là xử lý thiếu `dist` rõ ràng + README.
- `components/integrations/include/anydrip/integrations/router.hpp:26` comment vẫn ghi `status|providers|models` (file thuộc phạm vi ANYD-3, không sửa); nên cập nhật thêm `combos` khi merge.
- `tests/integration/fleet_lab.py:99` (`link_release`) báo `FileNotFoundError` thô nếu `--release` trỏ sai; có thể cải thiện message (ngoài phạm vi file của tôi).
- Hành vi sản phẩm quan sát khi test (thuộc `components/control/src/fleet/*` của ANYD-3, không sửa): sau `proxies block` rồi `proxies allow`, member vẫn giữ `avoid` trỏ vào proxy vừa allow nên không tự bind lại proxy đó cho đến khi có proxy khác; test của tôi dùng proxy dự phòng để member trở lại. Captain/ANYD-3 cân nhắc xem `allow` có nên xóa `avoid` không.
- `tests/integration/providers.py` có thêm case `router_views` (file không nằm trong danh sách chồng lấn của ANYD-3/6; lưu ý khi merge).

## PR

- Chưa mở PR (brief không yêu cầu; chỉ commit nhánh story).
- Nhánh `story/fix-contract-docs-tests` đã push lên `origin` (commit code `d0a5ff0`, commit báo cáo theo sau). Không push main.

## Needs

- Không có blocker. Cần Captain quyết định cách xử lý `tests/lab/harness.py` (ANYD-6) và việc chuyển `managed.py` sang mô hình fleet (hoặc bỏ khỏi README nếu chưa muốn migrate).

## Cost

- Không dùng dịch vụ trả phí/tài khoản. Thời gian máy: build 322s (lần đầu) + 16.5s incremental; ctest 71.19s; các lần chạy real 9Router 0.6.5 13.7–19.2s/lần; acceptance F9 17.8s.

## Lesson

- Contract và code dễ lệch ở các "read-only view": khi contract liệt kê action, phải map đúng API thật của 9Router (`/api/combos` list/single) và áp dụng cùng chính sách redaction (`clean`) như `providers`.
- Test tích hợp import helper từ module test khác sẽ vỡ im lặng khi mô hình đổi; nên giữ helper real-router trong `fleet_lab.py`, fake-router trong `providers.py`/`provider_fixtures.py`, và validate release cache cục bộ (receipt + archive checksum) thay vì tải mới.
- Test packaging phải fail nhanh với hướng dẫn build (`python scripts/package.py out/release`) thay vì traceback `FileNotFoundError`.
- Lệnh trong README phải có `--release` vì `state/` bị gitignore; checkout mới không có `state/releases/0.6.5`.
- `onFailure: rebind-proxy` đặt `member.avoid` khi proxy bị block; `allow` không xóa `avoid` — test không nên giả định member bind lại ngay đúng proxy cũ.
