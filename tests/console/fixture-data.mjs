// Contract-shaped data for looking at the console without a gateway. Test use only.
// Scenarios: normal, empty, degraded, blocked, fifty.
const HOSTILE = "<img src=x onerror=alert(1)>";
const STEP = 5;
const latency = (base, count) => (count ? { count, avgMs: base, p50Ms: base * 0.8, p95Ms: base * 2.4, p99Ms: base * 3.9, maxMs: base * 6.2 } : null);
const wave = (index, period, low, high) => low + ((Math.sin(index / period) + 1) / 2) * (high - low);
const pad = (value) => String(value).padStart(2, "0");
const models = ["big-pickle", "deepseek-v4.1-flash-free", "mimo-v2.6-flash-free", "jev-1.13-free"];

const sourceNames = ["noi-bo", "cong-khai-a", "kho-cu"];
const reasons = {
  failed: "Chưa lần nào đạt kiểm tra.", quarantine: "Trượt kiểm tra nhiều lần liên tiếp.", unadmitted: "Nguồn chưa được đánh dấu tin cậy.", blocked: "Bạn đã chặn proxy này.",
  stale: "Kết quả kiểm tra đã cũ.", suspect: "Lần kiểm tra gần nhất không đạt.", unchecked: "Chưa kiểm tra lần nào.",
};

export function createData(scenario) {
  const started = Date.now() - 5 * 3600e3;
  const empty = scenario === "empty";
  const degraded = scenario === "degraded";
  const blocked = scenario === "blocked";
  const memberCount = scenario === "fifty" ? 50 : 5;
  let paused = false;

  const proxies = empty ? [] : Array.from({ length: 640 }, (_, index) => {
    const state = index < (degraded ? 6 : blocked ? 0 : memberCount + 9) ? "usable" : ["unchecked", "failed", "stale", "unadmitted", "blocked", "suspect", "quarantine"][index % 7];
    const protocol = ["http", "https", "socks5", "socks4"][index % 4], checked = !["unchecked", "unadmitted"].includes(state), good = ["usable", "stale", "suspect"].includes(state);
    const url = `${protocol}://${index % 5 ? "" : "user:secret@"}10.${20 + (index % 7)}.${index % 251}.${(index * 7) % 250}:${[8080, 3128, 1080][index % 3]}`;
    return {
      id: url, url, protocol, state, sources: [index % 9 ? sourceNames[index % 3] : "manual"], allowed: false, blocked: state === "blocked", checking: index % 80 === 30,
      ms: good ? 40 + ((index * 37) % 900) : 0, quality: good ? 0.5 + (index % 5) / 10 : 0, checks: checked ? 1 + (index % 13) : 0, failures: good ? 0 : checked ? 1 + (index % 4) : 0,
      checkedAt: checked ? Date.now() - index * 4100 : 0, verifiedAt: good ? Date.now() - index * 4100 : 0, cooldownUntil: 0, error: ["failed", "quarantine"].includes(state) ? "timeout" : "", reason: reasons[state] || "",
    };
  });

  function makeFleet(id, name, count, phase, extra = {}) {
    const free = proxies.filter((proxy) => proxy.state === "usable" && !fleets.some((fleet) => fleet.members.some((member) => member.proxy === proxy.url)));
    const key = "Kiểm tra khoá trong ANYDRIP_KEY_OPENCODE rồi bấm thử lại.";
    const members = Array.from({ length: count }, (_, index) => {
      let state = "ready", reason = "", action = "";
      if (phase === "blocked") [state, reason, action] = ["auth", "Dịch vụ AI từ chối khoá hoặc quyền (mã 401).", key];
      else if (phase === "paused") [state, reason, action] = ["paused", "Nhóm đang tạm dừng.", "Bấm chạy tiếp."];
      else if (phase === "supplying" || (phase === "degraded" && index >= 3)) [state, reason] = ["no_proxy", "Chưa đủ proxy đạt kiểm tra, đang tìm thêm."];
      else if (scenario === "fifty" && index % 11 === 5) [state, reason] = ["cooldown", "Dịch vụ AI báo gửi quá nhanh, đang chờ hết thời gian."];
      const used = ["ready", "auth", "cooldown"].includes(state);
      // null: the user has to act; 0: being worked on, no fixed time; a tick: the wait ends then.
      const next = state === "cooldown" ? Date.now() + 30e3 : ["auth", "broken", "no_key"].includes(state) ? null : 0;
      return { id: `${id}-${index + 1}`, name: `${name}-${pad(index + 1)}`, clientId: "c-" + (7919 * (index + 3)).toString(16) + "a41f", machineId: "m-" + (104729 * (index + 5)).toString(16), proxy: used ? free[index]?.url || "" : "",
        state, reason, action, nextAttemptAt: next, keyEnv: "ANYDRIP_KEY_OPENCODE_" + (index + 1), createdAt: Date.now() - 7200e3 + index * 60e3, replaces: null, connectionId: used ? `conn-${id}-${index}` : "", lastOkAt: used ? Date.now() - index * 9000 : 0, requests: used ? 240 + index * 17 : 0, failures: state === "ready" ? index % 3 : used ? 9 : 0, failovers: used ? index % 2 : 0, p95Ms: used ? 1300 + index * 40 : null, ttfbP95Ms: used ? 900 + index * 30 : null };
    });
    const reason = { paused: { code: "paused", message: "Nhóm đang tạm dừng.", action: "Bấm chạy tiếp." }, blocked: { code: "auth_failed", message: "Dịch vụ AI từ chối khoá hoặc quyền (mã 401).", action: key }, degraded: { code: "proxy_shortage", message: "Chưa đủ proxy đạt kiểm tra, đang tìm thêm." }, supplying: { code: "proxy_shortage", message: "Chưa đủ proxy đạt kiểm tra, đang tìm thêm." } }[phase] || null;
    const traffic = { requests: members.reduce((sum, member) => sum + member.requests, 0), ok: members.reduce((sum, member) => sum + member.requests - member.failures, 0), failed: members.reduce((sum, member) => sum + member.failures, 0), failovers: phase === "ready" ? 2 : 0, switches: phase === "ready" ? 2 : 0, failover: latency(240, phase === "ready" ? 2 : 0), ttfb: latency(420, members.some((member) => member.requests) ? 20 : 0) };
    return { id, name, enabled: phase !== "paused", count, combo: { name: name + "-combo", strategy: "round-robin" },
      upstream: { kind: "openai-compatible", apiType: "chat", baseUrl: "https://opencode.ai/zen/v1", keyEnv: "ANYDRIP_KEY_OPENCODE_{n}", models: models.slice(0, 2) }, proxy: { mode: "exclusive", protocols: [] },
      identity: { clientHeader: "X-AnyDrip-Client-Id", machineHeader: "X-AnyDrip-Machine-Id", userAgent: "" }, recovery: {},
      provider: { name, baseUrl: "http://127.0.0.1:20130/bridge/" + id + "/v1", registered: true },
      phase, ready: members.filter((member) => member.state === "ready").length, desired: count, reason,
      nextAttemptAt: ["degraded", "supplying"].includes(phase) ? Date.now() + 24e3 : ["blocked", "paused"].includes(phase) ? null : 0, removing: false, replacements: [], members, traffic, ...extra };
  }
  const fleets = [];
  if (!empty) {
    fleets.push(makeFleet("f1", "opencode", memberCount, blocked ? "blocked" : degraded ? "degraded" : "ready"));
    fleets.push(makeFleet("f2", "du-phong", 2, "paused"));
  }
  if (degraded) {
    // Every way a provider can be out of work, plus a replacement on its way and two finished ones.
    const [fleet] = fleets, [first, old, limited, refused, broken] = fleet.members, busy = { proxy: old.proxy, connectionId: "conn-f1-1", requests: 200, failures: 7, lastOkAt: Date.now() - 300e3 };
    Object.assign(old, { state: "replacing", reason: "Provider hỏng đang được thay bằng provider mới.", nextAttemptAt: 0 });
    Object.assign(limited, { state: "cooldown", reason: "Dịch vụ AI báo gửi quá nhanh, đang chờ hết thời gian.", nextAttemptAt: Date.now() + 30e3 });
    Object.assign(refused, busy, { state: "auth", reason: "Dịch vụ AI từ chối khoá hoặc quyền (mã 403).", action: "Kiểm tra khoá trong ANYDRIP_KEY_OPENCODE_4 rồi bấm thử lại.", nextAttemptAt: null, connectionId: "conn-f1-3", proxy: proxies[3].url });
    Object.assign(broken, busy, { state: "broken", reason: "Provider bị hỏng nhưng đã hết số lần thay mới trong giờ này.", action: "Kiểm tra nguyên nhân rồi bấm thử lại.", nextAttemptAt: null, connectionId: "conn-f1-4", proxy: proxies[300].url });
    first.replaces = "f1-old-1";
    // A successor is a whole new provider: its own usable proxy and its own identity, never the ones of the old one.
    const taken = new Set(fleet.members.map((member) => member.proxy));
    const spare = proxies.find((proxy) => proxy.state === "usable" && !taken.has(proxy.url));
    fleet.members.push({ id: "f1-9", name: "opencode-09", clientId: "c-4d9e2b7f", machineId: "m-8a31c05e", proxy: spare.url, state: "standby",
      reason: "Đang chuẩn bị và thử provider thay thế.", action: "", nextAttemptAt: 0, keyEnv: "ANYDRIP_KEY_OPENCODE_9", replaces: old.id, createdAt: Date.now() - 20e3,
      requests: 0, failures: 0, lastOkAt: 0, p95Ms: null, connectionId: "" });
    fleet.replacements = [{ at: Date.now() - 3400e3, oldId: "f1-old-0", newId: "f1-old-1", reason: "errors" }, { at: Date.now() - 900e3, oldId: "f1-old-1", newId: first.id, reason: "proxy" }];
    fleet.ready = 1;
  }
  if (scenario === "fifty") Object.assign(fleets[0], { phase: "degraded", reason: { code: "rate_limited", message: "Dịch vụ AI báo gửi quá nhanh, đang chờ hết thời gian." } });

  const sources = empty ? [] : sourceNames.map((name, index) => ({ name, url: `https://lists.example.test/${index}.txt`, protocol: "http", enabled: index < 2, nextFetchAt: index < 2 ? Date.now() + 660e3 : 0, trusted: !index, status: ["updated", "error", "disabled"][index], error: index === 1 ? "HTTP 404" : "",
    fetchedAt: index < 2 ? Date.now() - 240e3 : 0, yield: { listed: index < 2 ? 320 - index * 90 : 0, held: proxies.filter((proxy) => proxy.sources.includes(name)).length, checked: index < 2 ? 150 : 0, passed: index < 2 ? 46 - index * 30 : 0, usable: proxies.filter((proxy) => proxy.sources.includes(name) && proxy.state === "usable").length } }));

  // Requests are generated from the clock so the lists move the way real traffic does.
  function requests() {
    if (empty) return [];
    const now = Date.now(), slot = 2300, current = Math.floor(now / slot);
    return Array.from({ length: 50 }, (_, back) => {
      const n = current - back, at = n * slot + ((n * 311) % 900), age = now - at, fail = blocked || n % 13 === 0, total = 900 + ((n * 733) % 6200);
      const over = age >= total, waitMs = (n * 13) % 300, tries = age < 300 ? 0 : n % 9 ? 1 : 2, ttfb = 300 + ((n * 97) % 500);
      return { at, over, event: over ? (fail ? "failed" : "completed") : "", error: over && fail ? (blocked ? "http_401" : "timeout") : "",
        id: "r" + n.toString(16), trace: "r" + n.toString(16), stage: tries ? "router" : "ingress", errorSource: over && fail ? "router" : "", harness: ["claude-code", "codex", "cline"][n % 3], provider: tries ? `f1-${(n % 5) + 1}` : "", model: n % 17 ? models[n % 4] : HOSTILE, group: "", attempt: tries,
        state: tries ? "active" : "queued", status: over ? (fail ? (blocked ? 401 : 502) : 200) : age > ttfb && tries ? 200 : 0, waitMs, totalMs: over ? total : age, upstreamMs: age, ttfbMs: age > ttfb ? ttfb : 0, committed: age > ttfb && tries > 0 };
    }).filter((row) => row.at <= now);
  }
  function series() {
    if (empty) return { stepSec: STEP, points: [] };
    const end = Math.floor(Date.now() / 1000 / STEP);
    const points = Array.from({ length: 180 }, (_, index) => {
      const n = end - 179 + index, quiet = n % 60 > 54, fail = n % 23 === 0;
      return { t: n * STEP * 1000, inRps: quiet ? 0 : wave(n, 9, 0.4, 3.2), outRps: quiet ? 0 : wave(n, 9, 0.5, 3.6), active: quiet ? 0 : Math.round(wave(n, 7, 1, 7)), queued: Math.max(0, Math.round(wave(n, 7, -4, 5))), peakActive: quiet ? 0 : Math.round(wave(n, 7, 2, 9)), peakQueued: Math.max(0, Math.round(wave(n, 7, -4, 5))), errors: fail || blocked ? 1 + (n % 3) : 0, p95Ms: quiet ? null : wave(n, 14, 900, 3400), ttfbP95Ms: quiet ? null : wave(n, 11, 300, 900), deadtimeP95Ms: quiet ? null : wave(n, 13, 100, 500), failovers: fail ? 1 : 0, breakerTrips: fail ? 1 : 0, retried: fail ? 1 : 0, usable: proxies.filter((proxy) => proxy.state === "usable").length };
    });
    // A gap where the application was not running.
    return { stepSec: STEP, points: points.filter((_, index) => index < 40 || index > 52) };
  }
  function problems() {
    const since = Date.now() - 372e3;
    if (blocked) return [
      { severity: "error", area: "fleet", fleet: "f1", message: "Nhóm opencode dừng: dịch vụ AI từ chối khóa (HTTP 401).", action: "Sửa giá trị biến ANYDRIP_KEY_OPENCODE rồi chọn Thử lại ngay trong trang nhóm.", since },
      { severity: "error", area: "supply", message: "Không có proxy nào dùng được, cần 8.", action: "Thêm nguồn proxy hoặc duyệt proxy đang chờ.", since },
      { severity: "warn", area: "router", message: "Chưa đăng nhập được trang quản trị 9Router.", action: "Mở Ứng dụng và 9Router, chọn Đăng nhập.", since }];
    if (degraded) return [{ severity: "warn", area: "supply", message: "Thiếu 4 proxy so với nhu cầu, đang kiểm tra 8 proxy.", action: "", since }];
    return [];
  }
  function snapshot() {
    const live = requests().filter((row) => !row.over).map(({ at, over, event, error, ...row }) => row), points = series(), usable = proxies.filter((proxy) => proxy.state === "usable").length;
    const wanted = fleets.filter((fleet) => fleet.enabled).reduce((sum, fleet) => sum + fleet.count, 0), demand = wanted && wanted + 3, last = points.points.at(-1);
    const count = (items) => items.reduce((sums, item) => ({ ...sums, [item]: (sums[item] || 0) + 1 }), {});
    const errors = empty ? [] : [{ code: "timeout", count: 14, lastAt: Date.now() - 42e3 }, { code: "http_429", count: 6, lastAt: Date.now() - 380e3 }, { code: "overload", count: 2, lastAt: Date.now() - 2400e3 }];
    const some = (values) => (empty ? Object.fromEntries(Object.keys(values).map((key) => [key, 0])) : values), rate = { rps: last?.inRps ?? 0, rpm: empty ? 0 : 118 };
    return {
      at: Date.now(), startedAt: started, uptimeMs: Date.now() - started, process: { cpu: 1.7, ramMiB: 64 },
      input: { baseUrl: "http://127.0.0.1:20129/v1", paused, draining: false, active: live.filter((row) => row.state === "active").length, queued: live.filter((row) => row.state === "queued").length, oldestQueuedMs: empty ? null : 210, peakActive: empty ? 0 : 6, peakQueued: empty ? 0 : 4, limits: { active: 8, queue: 100, maxPerSecond: 10, maxPerMinute: 0 }, rate,
        totals: some({ received: 18240, accepted: 18224, ok: 18090, failed: 121, rejected: 16, cancelled: 13, retried: 209 }), latency: latency(1240, empty ? 0 : 500), ttfb: latency(420, empty ? 0 : 500), queueWait: latency(80, empty ? 0 : 500), deadtime: latency(210, empty ? 0 : 500), errors, rejections: [], requests: live },
      router: { url: "http://127.0.0.1:20128", reachable: true, authenticated: !blocked, version: "0.6.5", active: empty ? 0 : 3, limit: 8, peakActive: empty ? 0 : 3, rate, totals: some({ attempts: 18449, ok: 18240, failed: 209, cancelled: 0, retried: 209, breakerTrips: 2 }), latency: latency(1180, empty ? 0 : 500), ttfb: latency(380, empty ? 0 : 500), deadtime: latency(40, empty ? 0 : 500), errors: errors.slice(0, 2), circuits: degraded ? [{ scope: "provider:f1-4", blockedMs: 9000, status: 503 }] : [] },
      output: { http: { active: empty ? 0 : 2, limit: 192, peakActive: empty ? 0 : 4, rate, totals: some({ received: 19040, accepted: 19022, rejected: 18, attempts: 19022, ok: 18800, failed: 222, cancelled: 4, failovers: 12, switches: 14 }), latency: latency(1010, empty ? 0 : 500), ttfb: latency(360, empty ? 0 : 500), deadtime: latency(150, empty ? 0 : 500), failover: latency(240, empty ? 0 : 500), errors: errors.slice(0, 1), rejections: [] },
        selection: latency(3, empty ? 0 : 500),
        tunnel: { active: empty ? 0 : 7, limit: 1024, peakSessions: empty ? 0 : 9, routeTrips: empty ? 0 : 4, warmHitRate: empty ? null : 0.68, raceWinRate: empty ? null : 0.12, totals: some({ requests: 9120, accepted: 9120, rejected: 0, opened: 9058, failed: 62, completed: 9051, warmHits: 6200, routeTrips: 4 }), setup: latency(180, empty ? 0 : 300), warm: { ready: empty ? 0 : 5, pending: 1, target: empty ? 0 : 6 },
          routes: fleets.flatMap((fleet) => fleet.members.filter((member) => member.proxy).map((member, index) => ({ target: "opencode.ai:443", proxy: member.proxy, state: index % 6 === 5 ? "cooldown" : index % 4 === 3 ? "recovering" : "ready", blockedUntil: index % 6 === 5 ? Date.now() + 30e3 : 0, failures: 0, inFlight: index % 3, connected: 320 + index * 11, failed: index % 4, ewmaMs: 160 + index * 21, bytesUp: 4e6 + index * 91000, bytesDown: 9e7 + index * 1310000, lastError: index % 4 ? "connect_failed" : "", lastAt: Date.now() - index * 3100 }))), errors: empty ? [] : [{ code: "connect_timeout", count: 51, lastAt: Date.now() - 65e3 }], rejections: [] } },
      supply: { total: proxies.length, usable, demand, reserve: 3, deficit: Math.max(0, demand - usable), checking: empty ? 0 : 8, byState: count(proxies.map((proxy) => proxy.state)), byProtocol: count(proxies.map((proxy) => proxy.protocol)), usableByProtocol: count(proxies.filter((proxy) => proxy.state === "usable").map((proxy) => proxy.protocol)), bySource: count(proxies.flatMap((proxy) => proxy.sources)), rates: { checkedPerMinute: empty ? 0 : 84 } },
      fleets: fleets.map(({ id, name, enabled, combo, phase, ready, desired, reason, nextAttemptAt, traffic }) => ({ id, name, enabled, combo, phase, ready, desired, reason, nextAttemptAt, traffic })), problems: problems(), series: points,
    };
  }
  function spans(row) {
    const { at, totalMs, waitMs, provider, trace } = row, left = totalMs - waitMs, lucky = proxies[1].url, unlucky = proxies[3].url;
    const span = (hop, name, offset, ms, extra = {}) => ({ id: at + offset * 10 + hop.length, area: "trace", trace, hop, name, at: at + offset, ms, status: extra.error ? "error" : "ok", error: "", fleet: "", provider: "", proxy: "", attempt: 1, ...extra });
    return [span("input", "request", 0, totalMs, { provider, error: row.error }), span("input", "queue", 0, waitMs), span("router", "attempt", waitMs + 5, 340, { provider, error: "http_502" }), span("router", "attempt", waitMs + 360, left - 370, { attempt: 2, provider, error: row.error }),
      span("tunnel", "dial", waitMs + 20, 300, { proxy: unlucky, provider, error: "connect_timeout" }), span("tunnel", "connect", waitMs + 370, 160, { proxy: lucky, provider }), span("tunnel", "session", waitMs + 370, left - 390, { proxy: lucky, provider }),
      span("output", "forward", waitMs + 365, left - 380, { provider, proxy: lucky, match: "inferred", error: row.error })].map((item) => ({ ...item, level: item.error ? "error" : "info" }));
  }
  function events() {
    if (empty) return [];
    const now = Math.floor(Date.now() / 3000);
    const requested = requests().filter((row) => row.over).flatMap(({ at, over, ...row }) => [{ ...row, id: at + row.totalMs, at: at + row.totalMs, area: "request", level: row.error ? "error" : "info" }, { ...row, id: at, at, area: "request", event: "accepted", error: "", status: 0, attempt: 0, provider: "", totalMs: 0, level: "info" }]);
    const steps = requests().filter((row) => row.over).slice(0, 4).flatMap(spans);
    const others = Array.from({ length: 700 }, (_, back) => {
      const n = now - back, area = ["tunnel", "supply", "fleet", "system", "trace"][n % 5], proxy = proxies[n % 60].url, base = { id: n * 3000, at: n * 3000, area, level: "info" };
      if (area === "tunnel") return n % 3 ? { ...base, event: "tunnel_open", provider: "f1-1", fleet: "f1", proxy, target: "opencode.ai:443", setupMs: 210 } : { ...base, event: "route_failed", level: "warn", provider: "f1-2", fleet: "f1", proxy, target: "opencode.ai:443", error: "connect_timeout" };
      if (area === "supply") return { ...base, event: "proxy_state", proxy, from: "stale", to: "usable" };
      if (area === "fleet") return n % 4 ? { ...base, event: "proxy_bound", fleet: "f1", provider: "f1-3", proxy } : { ...base, event: "member_cooldown", level: "error", fleet: "f1", provider: "f1-4", status: 429 };
      if (area === "trace") return { ...base, hop: "tunnel", name: "dial", status: "error", level: "error", error: "connect_timeout", proxy, ms: 3000, trace: "" };
      return { ...base, event: n % 7 ? "settings_changed" : "preset_save", ...(n % 7 ? { count: 2 } : { name: HOSTILE }) };
    });
    return [...requested, ...steps, ...others].sort((a, b) => b.id - a.id);
  }
  function trace(id) {
    const row = requests().find((item) => item.id === id);
    return { trace: id, spans: row?.over ? spans(row).sort((a, b) => a.at - b.at) : [] };
  }
  return { fleets, sources, proxies, snapshot, events, trace, makeFleet, setPaused: (value) => (paused = value) };
}
