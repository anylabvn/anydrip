// Longest wait for one console call before the server counts as unreachable.
const TIMEOUT_MS = 15000;

class ApiError extends Error {
  constructor(message, { code = "", field = "", offline = false } = {}) {
    super(message);
    this.code = code;
    this.field = field;
    this.offline = offline;
  }
}

// Every failure says what happened and what the operator can do next.
const offlineText = "Không kết nối được với AnyDrip. Kiểm tra ứng dụng còn chạy không rồi thử lại.";
function guidance(code, message) {
  if (code === "runtime_unavailable" && !/thử lại/i.test(message)) return message + " Trình quản lý tiến trình chưa sẵn sàng; thử lại sau vài giây.";
  return message;
}

export async function api(op, body = {}, timeoutMs = TIMEOUT_MS) {
  let response, data;
  try {
    response = await fetch("/control", {
      method: "POST",
      headers: { "X-AnyDrip": "1", "Content-Type": "application/json" },
      body: JSON.stringify({ ...body, op }),
      signal: AbortSignal.timeout(timeoutMs),
    });
  } catch {
    throw new ApiError(offlineText, { code: "offline", offline: true });
  }
  try {
    data = await response.json();
  } catch {
    throw new ApiError("AnyDrip trả lời sai định dạng (HTTP " + response.status + "). Có thể gateway và console không cùng phiên bản; hãy tải lại trang.", { code: "format" });
  }
  if (!response.ok || data?.error) {
    const nested = typeof data?.error === "object" ? data.error : {};
    const code = nested.code || (typeof data?.error === "string" ? data.error : "");
    const message = data?.message || nested.message || code || "Máy chủ trả lỗi HTTP " + response.status + ". Thử lại; nếu vẫn lỗi, xem Sự kiện hệ thống.";
    throw new ApiError(guidance(code, message), {
      code,
      field: data?.field || nested.field || "",
    });
  }
  return data;
}
