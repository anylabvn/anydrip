# Đề xuất công việc chờ duyệt, 2026-12-25 18:55

Đã dừng cả 5 agent. Dưới đây là hiện trạng đo được và kế hoạch chia việc để bạn duyệt trước khi tôi cho chạy lại.

## Quyết định của bạn (19:00)

1. `fleet.onRefusal` mặc định **`replace`**.
2. WARP/Tor: **chỉ dùng cái có sẵn** (endpoint SOCKS5 local), không tự dựng.
3. Proxy để test thật: **lấy từ proxy pool của app** (nguồn proxy app tự tải), hoặc WARP/Tor như các lựa chọn egress.
4. Model mẫu: `deepseek-v4.1-flash-free`, effort `high` — duyệt.
5. Thứ tự thực hiện: **A → C → B → E → D → F** — duyệt.

## Hiện trạng đo tại 18:55

| Hạng mục | Kết quả | Bằng chứng |
|---|---|---|
| Build `out/work-core` | xanh | `cmake --build out/work-core` → 0 lỗi |
| Schema | 119 keys, pass | `python scripts/check_settings.py` |
| Ranh giới component | 7/7 pass | `python scripts/check_architecture.py` |
| ctest | 8/9, chỉ `control` đỏ | `ctest --test-dir out/work-core` |
| Combo còn trong code | 46 chỗ ở `components/control` | `model.hpp:28`, `bridge.cpp:91`, `model.cpp:130/209` |
| Bridge vẫn theo member | `/bridge/<memberId>/v1` | `bridge.cpp:7` `memberScope` |
| `fleet.onRefusal` default | schema `replace`; C++ `model.hpp:10` vẫn `"wait"` | lệch |
| Key còn thiếu | `fleet.refusalStreakBeforeStop`, `router.retryAfterMaxSec`, `output.candidatesPerRequest` | chưa có trong schema |

Sự thật về opencode (tôi đã kiểm trực tiếp, không cần auth device code):
- `GET https://opencode.ai/zen/v1/models` + `Authorization: Bearer public` + `User-Agent: opencode/1.18.31` → 145 model, gồm `deepseek-v4.1-flash-free` (reasoning effort low/high/max).
- `POST …/zen/v1/chat/completions` model đó, `reasoning_effort: high` → `FreeUsageLimitError`: hạn mức free tính **theo IP**.
- Kết luận: xoay IP ra là điều kiện để chạy thật, và đó đúng là việc của output relay.

## Phạm vi từng phần

### A. Output relay thành pool + gỡ combo (control-fleet)
1. Fleet bỏ `combo`/`strategy`; `name` là tên provider trong 9Router và prefix model. Xoá `integrations/combo.hpp` khỏi `planner`, `commands`, `model`, `bridge`, `state`.
2. Một provider/fleet: `baseUrl <relay>/bridge/<fleetId>/v1`, key sinh riêng cho fleet, lưu cùng fleet, không ghi log.
3. Bridge nhận path theo fleet; bỏ `memberScope`/lease CONNECT theo member; relay nối trực tiếp proxy của từng candidate.
4. Mỗi request: danh sách candidate có thứ tự (active, verified, proxy còn dùng được, không frozen/cooldown), theo `proxy.mode` + health, tối đa `output.candidatesPerRequest`.
5. `fleet.onRefusal` default `replace` trong C++; `fleet.refusalStreakBeforeStop` là chốt chống quay vòng (0 = không dừng).
6. `p95Ms` thật từ traffic (hiện hardcode null ở `status.cpp:145`).
7. Migration: xoá node/connection/combo do app tạo, giữ member (clientId/machineId/proxy), tạo provider mới.

### B. Egress + danh tính (control-fleet + data-relay)
1. Egress là thuộc tính member: `http|https|socks4|socks5|warp|tor`; fleet khai báo egress cho phép.
2. Setting mới: `proxy.warpMode`, `proxy.torMode` (off/always/prefer), `proxy.egressIpUrl` (endpoint trả IP ra; rỗng = không dò).
3. Member status có `egress`, `exitIp`. Thay member = danh tính mới + proxy mới + IP ra mới.
4. WARP/Tor: chỉ **phát hiện và dùng** endpoint SOCKS5 local có sẵn (`proxy.warpUrl`, `proxy.torUrl`); không tự cài, không giả lập. Không có → member `supply` kèm `action`.
5. Danh tính cố định/member: `identity.clientHeader`, `identity.machineHeader`, `userAgent` + key riêng; không trộn giữa 2 member trong một request.

### C. Relay giữ lỗi (data-relay)
1. `OutputTarget.candidates`; thử lần lượt trong **một** exchange; cắt sớm (CONNECT quá `connectMs`, không byte đầu, reset, đứt trước khi gửi byte cho client).
2. Không retry sau khi đã gửi byte → abort stream, không hoàn tất giả.
3. Hết candidate → một lỗi cấu trúc `error.type` + `reasonCode` + `Retry-After`.
4. Input relay: circuit chặn mà còn budget → ngủ tới lúc mở, không trả 503 sớm; lỗi tạm retry trong job.
5. Sửa: JSON lồng sâu (C1), circuit dùng chung mọi combo (H6), clamp `Retry-After` bằng key mới, tunnel idle không pause route, dial mới bắt đầu không tính là lỗi proxy.
6. Đếm lỗi đã hấp thụ tại chỗ (`input.errors`, `output.*.errors`) + `problems[]` một lần/đợt.

### D. Console (ui-console)
1. Bỏ trường combo; fleet page = provider (tên/baseUrl/registered, không hiện key) + bảng pool (member, proxy, egress, exitIp, identity, state, requests, failures, lastOk, p95) + timeline replacements + ready/desired.
2. Mật độ config ở 1366×768, thời gian đọc được (`180000 ms` → `3 phút`), nghĩa của `0`, lý do dừng + `nextAttemptAt`, nút retry.
3. Hiện request đang bị hold: queued, oldestQueuedMs, retries, circuit đang chặn + đếm ngược.
4. Điều khiển process qua supervisor thật; QA ảnh 1366/1920, dark/light.

### E. Test thật (acceptance)
1. Provider `opencode` trong 9Router **nhúng** (20131): baseUrl `https://opencode.ai/zen/v1`, key `public`, UA `opencode/1.18.31`, model `deepseek-v4.1-flash-free`.
2. Một chat completion 200 qua đúng flow client → 20129 → 20131 → relay → proxy → opencode.ai. Direct đang bị `FreeUsageLimitError`; phải qua proxy thật. Không mock upstream, không đổi model.
3. Ghi bằng chứng: request 9Router gửi đi (trừ key), status, hạn mức có đổi khi đổi IP ra.
4. Sau đó: fleet 5 member / 5 proxy / 5 danh tính / 1 provider; kill proxy giữa dòng → 200 từ member khác; thay member xong ready về 5.
5. Không dùng 9Router ngoài (20128) — dùng ngoài là mất input relay.

### F. Docs
Đã hold đúng. Chỉ mở lại khi A xong (không còn `combo`, bridge theo fleet) và build+ctest xanh.

## Điều cần bạn quyết

1. **Chế độ mặc định của `fleet.onRefusal`**: tôi đã đặt `replace` (schema) theo contract; C++ còn `wait`. Chốt `replace`?
2. **Module egress**: chỉ *dùng* WARP/Tor có sẵn dưới dạng SOCKS5 local, hay bạn muốn app tự dựng đường (ví dụ tự chạy `warp-cli`/`tor`)? Tôi đề xuất chỉ dùng endpoint có sẵn.
3. **Proxy thật để test**: cần ít nhất một proxy ra được Internet cho test opencode. Bạn cấp nguồn (danh sách/URL), hay cho phép tôi dùng nguồn proxy công khai để test?
4. **Model mặc định của fleet mẫu**: `deepseek-v4.1-flash-free` effort `high` — dùng luôn cho acceptance?
5. **Thứ tự ưu tiên**: A → C → B → E → D → F như trên, hay bạn muốn khác (ví dụ E trước để có kết quả thật sớm)?
