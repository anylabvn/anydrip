# audit-305 — script chạy thật và kiểm chứng cho ANYD-5

Các script dưới đây là bản copy từ `C:/Users/Admin/.capy/work/anydrip-305-a/` (work dir audit), giữ nguyên để tái hiện các lỗi trong `reports/ANYD-5.md`. Chúng dùng cổng/state riêng, không đụng live.

## Thành phần

- `launch.py` — chạy supervisor thật (`node apps/supervisor/start.mjs`) với `ANYDRIP_HOME=C:/Users/Admin/.capy/work/anydrip-305-a/state`, `ANYDRIP_BIN=<repo>/out/release/anydrip.exe`, `ANYDRIP_HEADLESS=1`, `ANYDRIP_KEY_LAB=audit-key-305`; ghi PID vào `supervisor.pid`.
- `stop_supervisor.py` — gửi `CTRL_BREAK_EVENT` tới supervisor (đóng sạch) rồi chờ thoát.
- `ctl.py` — gọi control API `http://127.0.0.1:21150/control` (`python ctl.py <op> '<json>'`).
- `fixtures.py` + `start_fixtures.py` — fixture loopback: upstream `127.0.0.1:21300` (trả SSE/JSON, đổi status qua control `21305`), 3 proxy `21301–21303`, list source `21304`, control `21305`.
- `proxy4.py` + `start_proxy4.py` — proxy phụ `127.0.0.1:21306` (dùng cho F4: thay member khi có proxy trống).
- `start_fixture_console.py` — chạy `tests/console/fixture-server.mjs` ở cổng `21240` (bản riêng, không đụng fixture live `20240`).
- `browser_check_21240.py` — bản copy `tests/console/browser_check.py` trỏ về fixture console `21240` (59 checks).
- `console_audit.py` — chụp 23 trang × 1366×768/1920×1080 × sáng/tối (rỗng + có dữ liệu), gom console error/pageerror/request fail/layout overflow.
- `console_interact1.py`, `console_interact2.py` — bấm tab/nút/form/dialog thật trên console (overview, input/router/output/supply/fleets config, requests, charts, fleets, optimize, inventory, sources, trace, events, config, presets, system, topbar).
- `time_router.py` — đo cold start 9Router 0.6.5 (DATA_DIR mới) tới khi `/api/settings` trả lời.

## Thứ tự chạy lại

```text
python scripts/deps.py
cmake -S . -B out/release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/release
ctest --test-dir out/release --output-on-failure

python C:/Users/Admin/.capy/work/anydrip-305-a/start_fixtures.py
python C:/Users/Admin/.capy/work/anydrip-305-a/start_proxy4.py
python C:/Users/Admin/.capy/work/anydrip-305-a/launch.py
python C:/Users/Admin/.capy/work/anydrip-305-a/ctl.py runtime '{"action":"connect","password":"anydrip-audit-305"}'
python C:/Users/Admin/.capy/work/anydrip-305-a/console_audit.py
python C:/Users/Admin/.capy/work/anydrip-305-a/console_interact1.py
python C:/Users/Admin/.capy/work/anydrip-305-a/console_interact2.py
python C:/Users/Admin/.capy/work/anydrip-305-a/start_fixture_console.py
python C:/Users/Admin/.capy/work/anydrip-305-a/browser_check_21240.py
```

Ghi chú: `state/runtime.json` cần đặt `system.gatewayPort=21148`, `system.adminPort=21150`, `system.routerPort=21128`, `system.listen=127.0.0.1`, `system.openBrowser=false`, `system.autoUpdate=false`, `system.updateCheckHours=0`; 9Router 0.6.5 được supervisor tải pinned release vào `state/releases/0.6.5` với `DATA_DIR` riêng dưới `state/router/`.
