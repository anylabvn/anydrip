# AnyDrip trong container (rootless Podman)

Image gói toàn bộ AnyDrip: gateway/input relay (20128), 9Router nội bộ (20129), console + control API
(20150), source hub (VPN/proxy: Psiphon, Tor, WARP) và bootstrap cấu hình ban đầu.

## Cổng và dữ liệu

| Cổng host | Vai trò |
| --- | --- |
| `127.0.0.1:20128` | Input relay cho client (`http://127.0.0.1:20128/v1`) |
| `127.0.0.1:20150` | Console (`http://127.0.0.1:20150/`) và control API |
| `20129` | 9Router nội bộ trong container, không publish ra host |
| `20151` | Socat nội bộ chuyển tiếp console; compose map `20150:20151` để Host header khớp admin port |

Toàn bộ dữ liệu nằm trong volume `/data` (`anydrip-data`): state gateway, 9Router DB, log, cấu hình
nguồn. Khóa API miễn phí do 9Router tạo nằm ở `/data/free-key.txt` (mode 600):

```sh
podman exec anydrip cat /data/free-key.txt
```

Console kiểm tra Host header phải là `127.0.0.1:20150` (hoặc `localhost:20150`). Vì vậy khi đổi cổng
console trên host, hãy đặt `ANYDRIP_ADMIN_PORT` bằng đúng cổng host đó và map cổng host vào `20151`.

## Chạy bằng Podman rootless (WSL2)

Trong WSL (distro đã cài Podman, ví dụ `anydrip`):

```sh
export XDG_RUNTIME_DIR=/run/user/1000
export DBUS_SESSION_BUS_ADDRESS=unix:path=/dev/null
cd /mnt/c/Users/Admin/.capy/worktrees/jam_01MAVP7MT3WV87CEMZ9YNW9TNA/anydrip
podman --cgroup-manager=cgroupfs build -t anydrip:local -f docker/Dockerfile .
podman --cgroup-manager=cgroupfs run -d --name anydrip --restart unless-stopped \
  -p 127.0.0.1:20128:20128 -p 127.0.0.1:20150:20151 \
  -v anydrip-data:/data anydrip:local
```

Nếu đang chạy bản Windows trên 20128/20150, dừng bản đó trước (hoặc đổi cổng host và
`ANYDRIP_ADMIN_PORT` như trên) để tránh trùng cổng.

## Chạy bằng compose

```sh
podman-compose -f docker/docker-compose.yml up -d --build
# hoặc: docker compose -f docker/docker-compose.yml up -d --build
```

Compose publish `127.0.0.1:20128` (input relay) và `127.0.0.1:20150` (console), volume
`anydrip-data:/data`, healthcheck qua admin port nội bộ.

## Biến môi trường

| Biến | Mặc định | Ý nghĩa |
| --- | --- | --- |
| `ANYDRIP_FLEET_COUNT` | `20` | Số provider trong pool của nhóm `oc` |
| `ANYDRIP_FLEET_NAME` | `oc` | Tên nhóm/provider trong 9Router |
| `ANYDRIP_MODEL` | `deepseek-v4.1-flash-free` | Mô hình khai báo cho nhóm |
| `ANYDRIP_UPSTREAM` | `https://opencode.ai/inference/v1` | Upstream của nhóm |
| `ANYDRIP_PSIPHON_SLOTS` | `12` | Số phiên Psiphon (tối đa 50) |
| `ANYDRIP_TOR_INSTANCES` | `2` | Số instance Tor (tối đa 16) |
| `ANYDRIP_WARP_ENABLED` | `1` | Bật/tắt WARP |
| `ANYDRIP_PUBLIC_SOURCES` | `1` | Thêm danh sách proxy công khai từ `docker/public_sources.json` |
| `ANYDRIP_CONNECTIONS` | `192` | Giới hạn kết nối đồng thời của gateway |
| `ANYDRIP_PSIPHON_ROTATE_SEC` | `300` | Chu kỳ đổi phiên Psiphon |
| `ANYDRIP_TOR_ROTATE_SEC` | `300` | Chu kỳ đổi mạch Tor |
| `ANYDRIP_WARP_ROTATE_SEC` | `600` | Chu kỳ đổi WARP |
| `ANYDRIP_ADMIN_PORT` | `20150` | Cổng admin/console bên trong container |
| `ANYDRIP_CONSOLE_PORT` | `20151` | Cổng socat bên trong container |
| `ANYDRIP_HUB_PORT` | `23700` | Cổng source hub nội bộ |
| `ANYDRIP_ROUTER_PORT` | `20129` | Cổng 9Router nội bộ |

## Bootstrap lần đầu

Khi volume còn mới, `bootstrap_anydrip.py` ghi cấu hình gateway (kiểm tra proxy qua gstatic, admission
`trusted-sources`, giới hạn hàng đợi/retry, tắt auto-start 9Router trong gateway), thêm nguồn
`psiphon`/`tor`/`warp` từ source hub cùng danh sách proxy công khai, kích hoạt fetch nguồn và tạo nhóm
`oc` (count theo `ANYDRIP_FLEET_COUNT`). Hoàn tất được đánh dấu bằng `/data/anydrip/.docker-bootstrap-v1`;
muốn seed lại từ đầu, xóa volume hoặc marker rồi khởi động lại container.

Nhật ký: `podman exec anydrip sh -c 'tail -n 50 /data/logs/*.log'`.

## Ghi chú nguồn IP

Các nguồn miễn phí (Psiphon/Tor/WARP, proxy công khai, tài khoản VPN miễn phí) đều dùng IP chung hoặc
datacenter; opencode.ai giới hạn theo IP và trả 429 cho hầu hết các exit này. Container vẫn kiểm tra,
gán proxy và chuyển tiếp đúng đường; muốn nhóm `oc` đạt `ready` cần thêm proxy residential (có trial/
trả phí) hoặc IP riêng từ VM/cloud. Có thể tắt bớt nguồn công khai bằng `ANYDRIP_PUBLIC_SOURCES=0` để
giảm tải kiểm tra.
