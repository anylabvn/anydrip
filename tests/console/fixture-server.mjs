// Serves apps/console with made-up answers for POST /control, on loopback only.
// node tests/console/fixture-server.mjs [port]
// GET /fixture?scenario=normal|empty|degraded|blocked|fifty resets the data, /fixture?down=1|0 cuts or restores /control,
// /fixture?fail=<op> makes one operation return an error, /fixture?calls=1 lists the changes received.
import { createServer } from "node:http";
import { readFile } from "node:fs/promises";
import path from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import { createData } from "./fixture-data.mjs";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");
const web = path.join(root, "apps/console");
const port = Number(process.argv[2] || 20240);
const { brokenRules, checkValue } = await import(pathToFileURL(path.join(web, "config/validate.js")));
const schema = JSON.parse(await readFile(path.join(root, "config/settings.schema.json"), "utf8"));
const types = { ".js": "text/javascript", ".css": "text/css", ".png": "image/png", ".woff2": "font/woff2", ".html": "text/html; charset=utf-8" };
const defaults = () => Object.fromEntries(schema.settings.map((spec) => [spec.key, structuredClone(spec.default)]));

let data, values, presets, runtime, down = false, failing = "", calls = [];
function reset(scenario) {
  data = createData(scenario);
  values = defaults();
  presets = [{ name: "ban-dem", values: { "input.maxActive": 2, "input.maxPerSecond": 3 } }];
  runtime = { managed: true, version: "0.6.5", previous: "0.6.4", latest: "0.6.6", running: true, busy: false, fault: "", checked: new Date(Date.now() - 36e5).toISOString(), setup: scenario === "empty" };
  calls = [];
}
reset("normal");

class Refused extends Error {
  constructor(message, field, code = "invalid") { super(message); Object.assign(this, { field, code }); }
}
function writeSettings(patch, resets) {
  const next = { ...values };
  for (const key of resets) next[key] = structuredClone(schema.settings.find((spec) => spec.key === key).default);
  for (const [key, value] of Object.entries(patch)) {
    const spec = schema.settings.find((item) => item.key === key);
    const problem = spec ? checkValue(spec, value) : "Không có thông số này.";
    if (problem) throw new Refused(problem, key);
    next[key] = value;
  }
  const [broken] = brokenRules(schema.rules, (key) => next[key]);
  if (broken) throw new Refused(broken.message, broken.left);
  // Stands in for a check only the server can do.
  if (next["proxy.checkUrl"]?.includes("bad.test")) throw new Refused("Không kết nối được tới địa chỉ này.", "proxy.checkUrl");
  values = next;
  return { values };
}
const byId = (list, id) => list.find((item) => item.id === id);
// Like the server: objects are merged and null removes a key.
function merge(target, patch) {
  for (const [key, value] of Object.entries(patch)) {
    if (value === null) delete target[key];
    else if (value && typeof value === "object" && !Array.isArray(value)) target[key] = merge({ ...target[key] }, value);
    else target[key] = value;
  }
  return target;
}
function fleetAction(query) {
  if (query.action === "list") return { fleets: data.fleets };
  if (query.action === "save") {
    const { fleet } = query, known = byId(data.fleets, fleet.id);
    if (fleet.count > values["fleet.maxMembers"]) throw new Refused("Nhiều nhất " + values["fleet.maxMembers"] + " provider.", "count");
    if (data.fleets.some((item) => item !== known && item.name === fleet.name)) throw new Refused("Tên này đã được dùng.", "name");
    const made = merge(data.makeFleet(known?.id || "f" + Date.now(), fleet.name, fleet.count, "supplying"), fleet);
    if (known) data.fleets.splice(data.fleets.indexOf(known), 1, made); else data.fleets.push(made);
    advance(made);
    return { fleet: made };
  }
  const fleet = byId(data.fleets, query.id);
  if (query.action === "remove") data.fleets.splice(data.fleets.indexOf(fleet), 1);
  if (query.action === "pause") Object.assign(fleet, { enabled: false, phase: "paused" });
  if (query.action === "resume" || query.action === "retry") { fleet.enabled = true; advance(fleet); }
  return { fleet };
}
// Members become ready one after another, as the real loop would report them.
function advance(fleet) {
  const taken = new Set(data.fleets.flatMap((item) => item.members.map((member) => member.proxy))), free = data.proxies.filter((proxy) => proxy.state === "usable" && !taken.has(proxy.url));
  Object.assign(fleet, { phase: "provisioning", reason: null, nextAttemptAt: 0 });
  fleet.members.forEach((member, index) => setTimeout(() => {
    Object.assign(member, { state: "ready", reason: "", action: "", proxy: member.proxy || free[index]?.url || "", connectionId: `conn-${fleet.id}-${index}`, lastOkAt: Date.now() });
    fleet.ready = fleet.members.filter((item) => item.state === "ready").length;
    if (fleet.ready === fleet.desired) fleet.phase = "ready";
  }, 700 * (index + 1)));
}
function proxyAction({ action, filter = {}, sort = "", offset = 0, limit = 100, ids = [], text }) {
  if (action === "add") {
    const lines = text.split("\n").map((line) => line.trim()).filter(Boolean);
    for (const line of lines) data.proxies.unshift({ ...data.proxies[0], id: line, url: line.includes("://") ? line : "http://" + line, protocol: "http", state: "unchecked", reason: "Chưa kiểm tra lần nào.", sources: ["manual"], ms: 0, quality: 0, failures: 0, checkedAt: 0, verifiedAt: 0 });
    return { ok: true, count: lines.length };
  }
  if (action !== "list") {
    const picked = data.proxies.filter((proxy) => ids.includes(proxy.id));
    if (action === "check") picked.forEach((proxy) => (proxy.checking = true));
    else if (action === "remove") data.proxies.splice(0, Infinity, ...data.proxies.filter((proxy) => !ids.includes(proxy.id)));
    else picked.forEach((proxy) => (proxy.state = { allow: "unchecked", block: "blocked" }[action]));
    return { ok: true, count: ids.length };
  }
  const key = sort.replace("-", ""), sign = sort.startsWith("-") ? -1 : 1;
  if (key && !["url", "protocol", "state", "ms", "quality", "checkedAt", "verifiedAt", "failures"].includes(key)) throw new Refused("Không sắp xếp được theo cột này.", "sort");
  const rows = data.proxies.filter((proxy) => (!filter.text || proxy.url.includes(filter.text)) && (!filter.state || proxy.state === filter.state) && (!filter.protocol || proxy.protocol === filter.protocol) && (!filter.source || proxy.sources.includes(filter.source)));
  if (key) rows.sort((a, b) => (a[key] > b[key] ? 1 : a[key] < b[key] ? -1 : 0) * sign);
  return { rows: rows.slice(offset, offset + limit), total: rows.length };
}
// Mirrors the supervisor: one action at a time, its own state, and a busy answer while it runs.
function runtimeAction({ action, password }) {
  const status = () => ({
    managed: true, version: runtime.version, previous: runtime.previous, latest: runtime.latest,
    hasUpdate: runtime.version !== runtime.latest && !!runtime.checked, running: runtime.running,
    busy: runtime.busy, checked: runtime.checked, fault: runtime.fault, setup: runtime.setup,
  });
  if (action === "status") return status();
  if (runtime.busy) throw new Refused("Đang bận, thử lại sau.", undefined, "busy");
  if (action === "connect") {
    if (!password || password.length < 8) throw new Refused("Mật khẩu có ít nhất 8 ký tự.", undefined, "invalid");
    runtime.setup = false;
    return { session: "fixture", connected: true };
  }
  if (!["start", "stop", "restart", "check", "update", "rollback", "restartGateway"].includes(action)) throw new Refused("Không rõ lệnh.", undefined, "invalid");
  runtime.busy = true;
  runtime.fault = "";
  try {
    if (action === "stop") runtime.running = false;
    else if (action === "start" || action === "restart") runtime.running = true;
    else if (action === "check") runtime.checked = new Date().toISOString();
    else if (action === "update") Object.assign(runtime, { previous: runtime.version, version: runtime.latest, running: true, checked: new Date().toISOString() });
    else if (action === "rollback") Object.assign(runtime, { version: runtime.previous, previous: runtime.latest, running: true });
    return status();
  } finally {
    runtime.busy = false;
  }
}
const operations = {
  schema: () => schema,
  settings: ({ values: patch = {}, reset: resets = [] }) => (Object.keys(patch).length || resets.length ? writeSettings(patch, resets) : { values }),
  monitor: () => data.snapshot(),
  fleets: fleetAction,
  proxies: proxyAction,
  sources({ action, source, name }) {
    const at = data.sources.findIndex((item) => item.name === (name || source?.name));
    if (action === "save") { if (at >= 0) Object.assign(data.sources[at], source); else data.sources.push({ status: "new", error: "", fetchedAt: 0, yield: { listed: 0, held: 0, checked: 0, passed: 0, usable: 0 }, ...source }); }
    if (action === "remove") data.sources.splice(at, 1);
    if (action === "fetch") data.sources[at].status = "fetching";
    return { sources: data.sources };
  },
  router({ action }) {
    const nodes = data.fleets.flatMap((fleet) => fleet.members.map((member) => ({ id: "node-" + member.id, name: "AnyDrip:" + member.id, type: fleet.upstream.kind, prefix: "ad-" + member.id })));
    const connections = data.fleets.flatMap((fleet) => fleet.members.filter((member) => member.connectionId).map((member) => ({ id: member.connectionId, name: "AnyDrip:" + member.id, provider: "node-" + member.id, isActive: true, testStatus: "active" })));
    connections.push({ id: "own-1", name: "ca-nhan", provider: "openrouter", isActive: false });
    const combos = data.fleets.map((fleet) => ({ id: "combo-" + fleet.id, name: fleet.combo.name, models: fleet.members.map((member) => `ad-${member.id}/${fleet.upstream.models[0]}`) }));
    return { status: { version: "0.6.5", reachable: true, authenticated: true, routing: { comboStrategy: "fallback", comboStrategies: Object.fromEntries(data.fleets.map((fleet) => [fleet.combo.name, { fallbackStrategy: fleet.combo.strategy }])) } }, models: { models: ["m1", "m2", "m3-large"].map((id) => ({ id })) }, providers: { nodes, connections }, combos: { combos } }[action];
  },
  events({ filter = {}, before, limit = 100 }) {
    const rows = data.events().filter((row) => (!before || row.id < before) && ["level", "area", "trace", "fleet", "provider", "proxy"].every((key) => !filter[key] || row[key] === filter[key]) && (!filter.text || JSON.stringify(row).toLowerCase().includes(filter.text.toLowerCase())));
    const page = rows.slice(0, limit);
    return { rows: page, next: rows.length > limit ? page.at(-1).id : null };
  },
  trace: ({ id }) => data.trace(id),
  presets({ action, name }) {
    if (action === "save") presets = [...presets.filter((item) => item.name !== name), { name, values: Object.fromEntries(Object.entries(values).filter(([key, value]) => JSON.stringify(value) !== JSON.stringify(defaults()[key]))) }];
    if (action === "remove") presets = presets.filter((item) => item.name !== name);
    if (action === "apply") values = { ...defaults(), ...presets.find((item) => item.name === name).values };
    return { presets, values };
  },
  runtime: runtimeAction,
  queue({ action }) { if (action === "pause" || action === "resume") data.setPaused(action === "pause"); return { ok: true }; },
};

const server = createServer(async (request, response) => {
  const url = new URL(request.url, "http://127.0.0.1");
  const reply = (status, body, type = "application/json") => response.writeHead(status, { "Content-Type": type, "Cache-Control": "no-store", "Content-Security-Policy": "default-src 'self'; img-src 'self' data:; frame-ancestors 'none'; base-uri 'none'" }).end(typeof body === "string" || Buffer.isBuffer(body) ? body : JSON.stringify(body));
  if (url.pathname === "/fixture") {
    if (url.searchParams.has("scenario")) reset(url.searchParams.get("scenario"));
    if (url.searchParams.has("down")) down = url.searchParams.get("down") === "1";
    if (url.searchParams.has("fail")) failing = url.searchParams.get("fail");
    return reply(200, { down, failing, calls });
  }
  if (url.pathname === "/control") {
    if (down) return request.socket.destroy();
    let body = "";
    for await (const chunk of request) body += chunk;
    const query = JSON.parse(body);
    if (request.headers["x-anydrip"] !== "1") return reply(403, { error: "control" });
    if (query.values || query.reset || !["list", "status", undefined].includes(query.action)) calls.push(query);
    try {
      if (query.op === failing) throw new Refused("Lỗi thử nghiệm của " + failing + ".", undefined, "test");
      return reply(200, operations[query.op](query));
    } catch (error) {
      return reply(400, { error: error.code || "internal", message: error.message, field: error.field });
    }
  }
  const file = path.normalize(path.join(web, url.pathname === "/" ? "index.html" : decodeURIComponent(url.pathname)));
  if (!file.startsWith(web + path.sep)) return reply(403, "", "text/plain");
  try { reply(200, await readFile(file), types[path.extname(file)] || "text/plain"); }
  catch { reply(404, "", "text/plain"); }
});
server.listen(port, "127.0.0.1", () => console.log("fixture http://127.0.0.1:" + port));
