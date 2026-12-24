// Keep terminology and units independent from the control layout.
const settings = {
  listen:
    "Địa chỉ nhận kết nối từ harness. Dùng 127.0.0.1 để giới hạn truy cập trên máy này.",
  gatewayPort:
    "Cổng nhận request của harness. Sau khi đổi, kiểm tra lại Base URL trong Tổng quan.",
  adminPort:
    "Cổng của cửa sổ AnyDrip trên máy này. Sau khi lưu, trình duyệt cần kết nối lại.",
  routerPort:
    "Cổng nội bộ của 9Router riêng. Đổi cổng này sẽ khởi động lại 9Router.",
  connections:
    "Số kết nối TCP tối đa đến gateway, bao gồm kết nối đang đọc nội dung và đang trả kết quả.",
  probe:
    "URL kiểm tra hạ tầng được phép dùng. Chỉ chấp nhận HTTP 204 hoặc nội dung anydrip-ok. Để trống để tắt.",
  prefix:
    "Phần đường dẫn thêm trước API khi chuyển tiếp. Để trống nếu 9Router dùng đường dẫn mặc định.",
  checkHours:
    "Khoảng cách giữa hai lần kiểm tra phiên bản trên npm. Nhập 0 để chỉ kiểm tra thủ công.",
  autoUpdate:
    "Khi có phiên bản mới, đợi hàng đợi trống và sao lưu dữ liệu trước khi đổi bản.",
  autoRestart:
    "Theo dõi các tiến trình của instance hiện tại và thử chạy lại sau khi thoát bất thường.",
  openBrowser:
    "Mở trang điều khiển khi khởi động. Tắt mục này vẫn cho phép truy cập bằng địa chỉ nội bộ.",
  startRouter: "Tự chạy bản 9Router đi kèm khi mở ứng dụng lần sau.",
  memoryMiB:
    "Ngân sách cho thân request và phần giữ chỗ buffer. Đây không phải giới hạn toàn bộ RAM tiến trình.",
  graceMs:
    "Thời gian tối đa cho các request đang xử lý khi gateway nhận yêu cầu tắt có kiểm soát.",
  lowReserve:
    "Khi số proxy còn hiệu lực xuống đến mức này, bộ tự cân chỉnh ưu tiên bổ sung dự phòng.",
  monitorQuietSec:
    "Khoảng nghỉ giữa những lần kiểm tra lại do cùng tín hiệu lỗi mạng từ log.",
  rps: "Số lần chuyển tiếp tối đa trong một giây trượt, tính cả lần thử lại. Nhập 0 để bỏ giới hạn này.",
  rpm: "Số lần chuyển tiếp tối đa trong 60 giây gần nhất. Nhập 0 để không giới hạn theo phút.",
  active:
    "Số request tối đa được gửi song song. Các request còn lại sẽ đợi đến lượt.",
  gapMs:
    "Khoảng nghỉ tối thiểu giữa hai lần gửi đến 9Router. Nhập 0 để không thêm độ trễ.",
  queue:
    "Số request được phép chờ. Khi hàng đợi đầy, gateway trả HTTP 503 cho request mới.",
  waitMs:
    "Thời gian tối đa từ lúc nhận đến lần gửi đầu tiên. Vượt ngưỡng, gateway trả HTTP 504.",
  deadlineMs:
    "Tổng thời gian tối đa của một request, bao gồm chờ, thử lại và nhận phản hồi.",
  timeoutMs:
    "Thời gian tối đa cho một lần gửi, không vượt quá thời gian còn lại của request.",
  connectMs:
    "Giới hạn thời gian thiết lập kết nối đến 9Router cho mỗi lần gửi.",
  retries:
    "Số lần được thử thêm trước khi gửi dữ liệu cho harness. Nhập 0 để không thử lại.",
  backoffMs:
    "Khoảng nghỉ trước lần thử lại đầu tiên. Mỗi lần tiếp theo tăng gấp đôi và vẫn tuân thủ Retry-After.",
  retryBudget:
    "Tổng số lần thử lại tối đa của toàn gateway trong 60 giây. Nhập 0 để tắt.",
  breaker:
    "Số lỗi tạm thời liên tiếp trước khi tạm ngừng chuyển request đến provider đó.",
  cooldownMs:
    "Thời gian tạm ngừng sau khi ngắt mạch. Yêu cầu chờ lâu hơn từ upstream vẫn được giữ.",
  initialKiB:
    "Lượng dữ liệu kiểm tra ban đầu. SSE được phát khi đã có sự kiện nội dung hợp lệ.",
  bufferKiB:
    "Giới hạn dữ liệu giữ lại cho một phản hồi. Khi vượt ngưỡng gateway báo buffer_limit.",
  logRows:
    "Số sự kiện gần nhất cần giữ trong SQLite. Việc dọn dữ liệu cũ chạy theo từng đợt.",
  fetchWorkers:
    "Số nguồn danh sách được đọc đồng thời. Tách biệt với tác vụ kiểm tra proxy.",
  checkWorkers:
    "Số phép kiểm tra proxy tối đa chạy cùng lúc, độc lập với lưu lượng harness.",
  probeMs:
    "Thời gian tối đa cho một lần kiểm tra proxy, bao gồm cả thời gian kết nối.",
  target: "Số vị trí hoạt động mong muốn trong pool do AnyDrip quản lý.",
  reserve:
    "Mức dự phòng dùng cho tự cân chỉnh. Khi đủ dự phòng, scanner giảm tải.",
  quarantine:
    "Số lần kiểm tra mạng thất bại liên tiếp trước khi cách ly endpoint.",
  recovery:
    "Số lần kiểm tra thành công liên tiếp cần thiết để đưa endpoint ra khỏi cách ly.",
  freshSec:
    "Thời gian một lần kiểm tra thành công còn hiệu lực. Nên dài hơn chu kỳ kiểm tra pool.",
  autoTune:
    "Điều chỉnh mức song song theo lượng dự phòng, không vượt số worker đã đặt.",
  healthSec:
    "Chu kỳ kiểm tra các endpoint đã phê duyệt, tính bằng giây. Nhập 0 để tắt.",
  scanSec:
    "Chu kỳ kiểm tra lại dự phòng và các endpoint cách ly. Nhập 0 để tắt.",
  monitorSec:
    "Chu kỳ đọc log 9Router. Chỉ lưu loại sự kiện, không sao chép nội dung log. 0 để tắt.",
  fetchSec:
    "Chu kỳ tải lại nguồn đang bật, tính bằng giây. Nhập 0 để chỉ thu thập thủ công.",
  syncSec:
    "Chu kỳ ghi các thay đổi của pool đã phê duyệt vào 9Router. Nhập 0 để đồng bộ thủ công.",
  providerSec:
    "Chu kỳ kiểm tra các kết nối đã chọn. Có thể phát sinh yêu cầu đến provider. Nhập 0 để tắt.",
  mode: "Adaptive tự chọn theo nội dung. Initial giữ phần đầu, Full giữ đến hết, Passthrough chuyển trực tiếp.",
  colorMode:
    "Chọn nền tối, sáng hoặc theo hệ thống. Thay đổi có hiệu lực ngay trên trình duyệt này.",
  size: "Chọn cỡ chữ cho giao diện trên thiết bị này.",
  resource: "Nhóm tài nguyên được đọc bằng API quản trị của 9Router.",
  providerId:
    "ID kết nối của 9Router khi xem model, quota hoặc kết quả kiểm tra.",
  operation: "Thao tác áp dụng cho các dòng đã đánh dấu trong trang hiện tại.",
  status: "Lọc endpoint theo trạng thái lần kiểm tra gần nhất.",
  category: "Lọc theo module đã phát sinh sự kiện.",
  search:
    "Tìm theo từ khóa. Có thể nhập ID request để xem các lần thử liên quan.",
  password: "Dùng mật khẩu của bản 9Router riêng để mở phiên quản trị.",
};
const commands = {
  overview: "Theo dõi số request, độ trễ và trạng thái hoạt động hiện tại.",
  queue: "Xem thời gian chờ, hủy từng request hoặc tạm dừng điều phối.",
  pool: "Xem độ ổn định, thời điểm kiểm tra và quyền sử dụng từng proxy.",
  sources: "Quản lý nguồn danh sách và theo dõi kết quả thu thập.",
  routing: "Xem cấu hình provider và định tuyến được 9Router công bố qua API.",
  router: "Mở dashboard gốc của 9Router trên máy này.",
  logs: "Tìm sự kiện theo ID, module hoặc loại lỗi rồi xuất kết quả.",
  settings: "Cấu hình ứng dụng, giới hạn, lịch chạy và giao diện.",
  pause: "Giữ request mới trong hàng đợi. Request đã gửi vẫn tiếp tục chạy.",
  resume: "Tiếp nhận và điều phối request trở lại.",
  drain: "Ngừng nhận request mới, xử lý hết các request đã nhận.",
  cancel: "Hủy request này và đóng kết nối tới upstream.",
  save: "Áp dụng các giới hạn và lịch tác vụ mà không khởi động lại.",
  network:
    "Lưu thiết lập tiến trình và khởi động lại gateway để nhận cấu hình mới.",
  jsonSetting:
    "Xem và chỉnh cấu hình chi tiết, bao gồm quy tắc theo harness, model và nhóm.",
  preset: "Lưu, sao chép hoặc khôi phục một bộ cấu hình vận hành.",
  preview: "Đọc trạng thái hiện tại và xem các thay đổi trước khi ghi.",
  collect:
    "Đọc các nguồn đang bật. Việc kiểm tra chạy riêng theo lịch scanner.",
  scan: "Quản lý tiến trình kiểm tra. Kết quả đã hoàn tất được lưu qua các phiên.",
  exportLogs: "Tải kết quả đang lọc dưới dạng JSON.",
  detail: "Xem đầy đủ các trường trạng thái đã ghi nhận cho sự kiện.",
  check: "Đọc phiên bản mới nhất từ npm mà chưa cài đặt.",
  update: "Tải và xác minh gói mới. Dữ liệu cũ được giữ để có thể quay về.",
  rollback: "Trở lại release và bản dữ liệu trước lần cập nhật.",
  restartGateway:
    "Chỉ khởi động lại tiến trình gateway. 9Router tiếp tục chạy.",
  restart: "Chờ các request hoàn tất trước khi chạy lại 9Router riêng.",
  start: "Khởi động bản 9Router đi kèm ứng dụng.",
  stop: "Dừng 9Router riêng. Gateway và trang quản trị vẫn hoạt động.",
  connect: "Mở phiên quản trị cho tab 9Router và các tác vụ tích hợp.",
  copy: "Sao chép Base URL để cấu hình harness.",
  find: "Tìm và mở nhanh một trang bằng Ctrl+K.",
  theme: "Chuyển giữa giao diện sáng và tối.",
  collapse: "Mở rộng hoặc thu gọn thanh điều hướng.",
};
const metrics = {
  "Lưu lượng đến": "Số request gateway đã nhận trong giây gần nhất.",
  "Đang xử lý":
    "Số request đã chuyển tiếp trên tổng số được phép chạy đồng thời.",
  "Thành công":
    "Tỷ lệ request hoàn tất thành công kể từ lúc gateway khởi động.",
  "Phản hồi TB":
    "Thời gian trung bình từ lúc tiếp nhận tới khi xử lý xong, gồm cả thời gian chờ.",
  "Đạt kiểm tra":
    "Đếm endpoint có trạng thái khỏe, chưa xét phê duyệt hoặc hết hạn.",
  "Đủ điều kiện":
    "Số endpoint đạt kiểm tra, còn hạn, tin cậy và đã được phê duyệt.",
  "Đã cách ly": "Các endpoint đang chờ kiểm tra lại sau nhiều lần thất bại.",
};
export function setupHelp() {
  const tip = document.createElement("div");
  tip.id = "help-tooltip";
  tip.setAttribute("role", "tooltip");
  tip.hidden = true;
  document.body.append(tip);
  let active,
    pending,
    X,
    Y,
    locked = false;
  function hide() {
    clearTimeout(pending);
    active?.removeAttribute("aria-describedby");
    active = null;
    tip.hidden = true;
    locked = false;
  }
  function position() {
    const box = tip.getBoundingClientRect();
    const x = Math.max(10, Math.min(X + 13, innerWidth - box.width - 12));
    const y =
      Y + 20 + box.height < innerHeight - 10
        ? Y + 20
        : Math.max(10, Y - box.height - 13);
    tip.style.transform = "translate(" + x + "px," + y + "px)";
  }
  function show(e, keyboard) {
    const el = e.target.closest(
      ".fields label,button,nav a,.metric,select,input,.button",
    );
    if (!el) {
      hide();
      return;
    }
    if (el === active) return;
    hide();
    const field = el.matches("label") ? el.querySelector("input,select") : el;
    const id = field?.id?.replace(/^f-/, "");
    const op = el.dataset.do === "rt" ? el.dataset.arg : el.dataset.do;
    const detail =
      settings[id] ||
      commands[op] ||
      commands[el.hash?.slice(1)] ||
      commands[id] ||
      metrics[el.querySelector("span")?.textContent];
    if (!detail) return;
    active = el;
    locked = keyboard;
    const box = el.getBoundingClientRect();
    X = keyboard ? box.left : e.clientX;
    Y = keyboard ? box.bottom : e.clientY;
    pending = setTimeout(
      () => {
        if (!el.isConnected) {
          hide();
          return;
        }
        tip.textContent = detail;
        el.setAttribute("aria-describedby", tip.id);
        tip.hidden = false;
        position();
      },
      keyboard ? 80 : 340,
    );
  }
  document.addEventListener("pointerover", (e) => {
    if (e.pointerType !== "touch") show(e, false);
  });
  document.addEventListener("pointermove", (e) => {
    if (active && !locked) {
      X = e.clientX;
      Y = e.clientY;
      if (!tip.hidden) position();
    }
  });
  document.addEventListener("pointerout", (e) => {
    if (active && !active.contains(e.relatedTarget)) hide();
  });
  document.addEventListener("focusin", (e) => {
    if (e.target.matches(":focus-visible")) show(e, true);
  });
  for (const event of ["focusout", "pointerdown", "scroll"])
    document.addEventListener(event, hide, true);
  document.addEventListener("keydown", (e) => {
    if (e.key === "Escape") hide();
  });
  window.addEventListener("blur", hide);
}
