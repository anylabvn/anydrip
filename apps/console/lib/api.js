// Longest wait for one console call before the server counts as unreachable.
const TIMEOUT_MS = 15000;

export class ApiError extends Error {
  constructor(message, { code = "", field = "", offline = false } = {}) {
    super(message);
    this.code = code;
    this.field = field;
    this.offline = offline;
  }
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
    throw new ApiError("Không kết nối được với AnyDrip.", { code: "offline", offline: true });
  }
  try {
    data = await response.json();
  } catch {
    throw new ApiError("AnyDrip trả lời sai định dạng (HTTP " + response.status + ").", { code: "format" });
  }
  if (!response.ok || data?.error) {
    const nested = typeof data?.error === "object" ? data.error : {};
    const code = nested.code || (typeof data?.error === "string" ? data.error : "");
    throw new ApiError(data?.message || nested.message || code || "Lỗi HTTP " + response.status, {
      code,
      field: data?.field || nested.field || "",
    });
  }
  return data;
}
