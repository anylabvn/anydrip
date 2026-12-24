import {
  loopback,
  defaults,
  validate,
  free,
  firstRunPorts,
} from "./network.mjs";
// The launcher owns only its two children. It never finds or kills processes by port.
import { spawn } from "node:child_process";
import { createServer } from "node:http";
import { randomBytes, randomUUID } from "node:crypto";
import { existsSync } from "node:fs";
import { mkdir, cp, readFile } from "node:fs/promises";
import { once } from "node:events";
import { setTimeout as sleep } from "node:timers/promises";
import { fileURLToPath } from "node:url";
import path from "node:path";
import {
  install,
  latest,
  newer,
  pinned,
  atomic,
  version,
} from "./releases.mjs";

const app = fileURLToPath(new URL("../../", import.meta.url));
const state = path.resolve(process.env.ANYDRIP_HOME || path.join(app, "state"));
const binary =
  process.env.ANYDRIP_BIN ||
  path.join(app, process.platform === "win32" ? "gateway.exe" : "anydrip");
const releases = path.join(state, "releases");
const config = path.join(state, "runtime.json");
const manifest = path.join(state, "active.json");
await mkdir(state, { recursive: true });
const secret = () => randomBytes(32).toString("hex");
const bootstrap = secret(),
  key = secret(),
  stopKey = secret();
let settings = validate({
  ...defaults,
  ...(existsSync(config) ? JSON.parse(await readFile(config)) : {}),
});
let record = existsSync(manifest)
  ? JSON.parse(await readFile(manifest))
  : { active: { ...pinned, data: randomUUID() }, previous: null };
const database = (slot) => {
  if (!version(slot.version) || !/^[a-f0-9-]{36}$/.test(slot.data))
    throw Error("Invalid release state");
  return path.join(state, "router", slot.data);
};
const address = (p) => "http://" + loopback + ":" + p;
const routerURL = () => address(settings.routerPort);
let currentSession = "";
let router = null,
  gateway = null,
  wanted = settings.startRouter,
  closing = false,
  busy = false,
  fault = "",
  available = null,
  checked = 0;
const live = (p) => p && p.exitCode === null && p.signalCode === null;
async function checkPorts(c) {
  if (
    c.gatewayPort !== settings.gatewayPort ||
    c.listen !== settings.listen ||
    !live(gateway)
  )
    await free(c.gatewayPort, c.listen);
  if (c.routerPort !== settings.routerPort || !live(router))
    await free(c.routerPort);
  if (c.adminPort !== settings.adminPort || !live(gateway))
    await free(c.adminPort);
}
async function stopChild(child) {
  if (!live(child)) return;
  const done = once(child, "exit");
  child.kill();
  await Promise.race([done, sleep(4000, null, { ref: false })]);
  if (live(child)) {
    child.kill("SIGKILL");
    await done;
  }
}
async function ready(child, url, accepted) {
  for (let i = 0; i < 120 && live(child); i++) {
    try {
      const r = await fetch(url, {
        redirect: "manual",
        signal: AbortSignal.timeout(1200),
      });
      await r.body?.cancel();
      if (accepted.includes(r.status) && live(child)) return;
    } catch {}
    await sleep(100);
  }
  await stopChild(child);
  throw Error("Startup health check failed " + new URL(url).port);
}
async function startRouter(slot = record.active) {
  const entry = await install(releases, slot);
  await free(settings.routerPort);
  const data = database(slot);
  await mkdir(data, { recursive: true });
  const env = {
    PORT: String(settings.routerPort),
    HOSTNAME: loopback,
    DATA_DIR: data,
    APPDATA: data,
    HOME: data,
    USERPROFILE: data,
    INITIAL_PASSWORD: bootstrap,
    NEXT_TELEMETRY_DISABLED: "1",
  };
  for (const k of [
    "PATH",
    "SystemRoot",
    "TEMP",
    "TMP",
    "ComSpec",
    "PATHEXT",
    "LOCALAPPDATA",
    "WINDIR",
    "LANG",
  ])
    if (process.env[k]) env[k] = process.env[k];
  const custom = path.join(path.dirname(entry), "custom-server.js");
  router = spawn(process.execPath, [existsSync(custom) ? custom : entry], {
    env,
    cwd: path.dirname(entry),
    windowsHide: true,
    stdio: "ignore",
  });
  await ready(router, routerURL() + "/api/settings", [200, 401]);
  await ready(router, routerURL() + "/dashboard", [200, 302, 307, 308]);
}
async function command(op, args = {}) {
  const r = await fetch(address(settings.adminPort) + "/control", {
    method: "POST",
    headers: { "X-AnyDrip": "1", "Content-Type": "application/json" },
    signal: AbortSignal.timeout(2500),
    body: JSON.stringify({ op, ...args }),
  });
  if (!r.ok) throw Error("Gateway unavailable");
  return r.json();
}
async function stopGateway() {
  if (!live(gateway)) return;
  try {
    await command("runtime", { action: "shutdown-gateway", key: stopKey });
  } catch {}
  for (let i = 0; i < 335 && live(gateway); i++) await sleep(100);
  await stopChild(gateway);
}
async function startGateway() {
  const c = settings;
  const args = [
    "--config",
    path.join(app, "config", "gateway.json"),
    "--port",
    c.gatewayPort,
    "--admin",
    c.adminPort,
    "--listen",
    c.listen,
    "--router",
    routerURL(),
    "--state",
    state,
    "--ui",
    fileURLToPath(new URL("../console", import.meta.url)),
    "--sources",
    path.join(state, "sources"),
    "--connections",
    c.connections,
  ];
  if (c.probe) args.push("--probe", c.probe);
  if (c.prefix) args.push("--prefix", c.prefix);
  const env = {
    ...process.env,
    ANYDRIP_MANAGER: address(manager.address().port) + "/" + key,
    ANYDRIP_SHUTDOWN: stopKey,
  };
  if (currentSession) env.ANYDRIP_ROUTER_COOKIE = currentSession;
  else delete env.ANYDRIP_ROUTER_COOKIE;
  delete env.ANYDRIP_ROUTER_TOKEN;
  gateway = spawn(binary, args.map(String), {
    env,
    windowsHide: true,
    stdio: ["ignore", "inherit", "inherit"],
  });
  gateway.on("error", () => {
    fault = "Cannot launch C++ gateway";
  });
  await ready(gateway, address(c.adminPort) + "/", [200]);
}
async function drained(fn) {
  const before = (await command("summary")).gateway;
  if (!before.drain) await command("queue", { action: "drain" });
  try {
    for (let i = 0; i < 60; i++) {
      if (!(await command("summary")).gateway.pending.length) return await fn();
      await sleep(200);
    }
    throw Error("Requests still active, retry later");
  } finally {
    if (!before.drain && live(gateway)) {
      await command("queue", { action: "resume" });
      if (before.paused) await command("queue", { action: "pause" });
    }
  }
}
async function activate(rollback) {
  if (!rollback) await check();
  const previous = record.active;
  const slot = rollback
    ? record.previous
    : { ...available, data: randomUUID() };
  if (!slot) throw Error("No rollback snapshot");
  if (!rollback && !newer(slot.version, previous.version)) return;
  await install(releases, slot);
  await drained(async () => {
    await stopChild(router);
    try {
      if (!rollback)
        await cp(database(previous), database(slot), {
          recursive: true,
          errorOnExist: true,
          force: false,
        });
      else if (!existsSync(database(slot)))
        throw Error("Rollback data missing");
      await startRouter(slot);
      const next = { active: slot, previous };
      await atomic(manifest, next);
      record = next;
      wanted = true;
    } catch (e) {
      await stopChild(router);
      await startRouter(previous);
      throw e;
    }
  });
}
async function check() {
  checked = Date.now();
  available = await latest();
}
async function configure(patch) {
  const next = validate({ ...settings, ...patch });
  await checkPorts(next);
  const old = settings;
  await stopGateway();
  const moved = next.routerPort !== old.routerPort;
  if (moved) await stopChild(router);
  settings = next;
  try {
    if (moved && wanted) await startRouter();
    await startGateway();
    await atomic(config, next);
  } catch (e) {
    await stopChild(gateway);
    if (moved) await stopChild(router);
    settings = old;
    if (moved && wanted) await startRouter();
    await startGateway();
    throw e;
  }
}
function status() {
  return {
    managed: true,
    settings,
    version: record.active.version,
    previous: record.previous?.version,
    latest: available?.version,
    hasUpdate: !!available && newer(available.version, record.active.version),
    running: !!live(router),
    busy,
    checked,
    fault,
    setup: !existsSync(path.join(database(record.active), "configured")),
  };
}
async function connect(password) {
  if (
    !live(router) ||
    typeof password !== "string" ||
    password.length < 8 ||
    password.length > 256
  )
    throw Error("Use 8–256 characters");
  const login = async (pw) => {
    const r = await fetch(routerURL() + "/api/auth/login", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      redirect: "error",
      body: JSON.stringify({ password: pw }),
      signal: AbortSignal.timeout(5000),
    });
    const cookie = r.headers.get("set-cookie")?.split(";")[0];
    if (!r.ok || !cookie) throw Error("Dashboard authentication failed");
    return cookie;
  };
  if (status().setup) {
    const cookie = await login(bootstrap);
    const r = await fetch(routerURL() + "/api/settings", {
      method: "PATCH",
      redirect: "error",
      headers: { "Content-Type": "application/json", Cookie: cookie },
      body: JSON.stringify({ newPassword: password }),
      signal: AbortSignal.timeout(5000),
    });
    if (!r.ok) throw Error("Password setup failed");
    await atomic(path.join(database(record.active), "configured"), true);
  }
  currentSession = await login(password);
  return { session: currentSession, connected: true };
}
async function act(q) {
  if (q.action === "status") return status();
  if (busy || closing) throw Error("Busy");
  busy = true;
  fault = "";
  let deferred = false;
  try {
    switch (q.action) {
      case "connect":
        return await connect(q.password);
      case "check":
        await check();
        break;
      case "update":
        await activate(false);
        break;
      case "rollback":
        await activate(true);
        break;
      case "stop":
        await drained(async () => {
          wanted = false;
          await stopChild(router);
        });
        break;
      case "restart":
      case "start":
        await drained(async () => {
          wanted = true;
          await stopChild(router);
          await startRouter();
        });
        break;
      case "save":
      case "restartGateway": {
        const next = validate({
          ...settings,
          ...(q.action === "save" ? q.body : {}),
        });
        await checkPorts(next);
        deferred = true;
        setTimeout(
          () =>
            configure(next)
              .catch((e) => {
                fault = e.message;
              })
              .finally(() => {
                busy = false;
              }),
          500,
        );
        return { restarting: true, adminPort: next.adminPort };
      }
      default:
        throw Error("Unknown runtime command");
    }
    return status();
  } finally {
    if (!deferred) busy = false;
  }
}
const manager = createServer(async (req, res) => {
  if (req.method !== "POST" || req.url !== "/" + key) {
    res.writeHead(404).end();
    return;
  }
  try {
    let body = "";
    for await (const chunk of req) {
      body += chunk;
      if (body.length > 16384) throw Error("Too large");
    }
    res.end(JSON.stringify(await act(JSON.parse(body))));
  } catch (e) {
    res.end(JSON.stringify({ error: e.message.slice(0, 150) }));
  }
});
async function shutdown() {
  if (closing) return;
  closing = true;
  await stopGateway();
  await stopChild(router);
  manager.close();
  process.exit();
}
for (const signal of ["SIGTERM", "SIGINT", "SIGHUP", "SIGBREAK"])
  process.on(signal, shutdown);
process.on("exit", () => {
  for (const p of [gateway, router]) if (live(p)) p.kill();
});
try {
  if (!existsSync(binary)) throw Error("Build gateway before starting");
  if (!existsSync(config)) settings = await firstRunPorts(settings);
  await checkPorts(settings);
  await mkdir(path.join(state, "sources"), { recursive: true });
  await atomic(config, settings);
  await atomic(manifest, record);
  manager.listen(0, loopback);
  await once(manager, "listening");
  if (wanted) await startRouter();
  await startGateway();
  if (
    settings.openBrowser &&
    process.platform === "win32" &&
    !process.env.ANYDRIP_HEADLESS
  )
    spawn("explorer.exe", [address(settings.adminPort)], {
      windowsHide: true,
      stdio: "ignore",
    }).unref();
  let attempts = 0;
  setInterval(async () => {
    if (busy || closing) return;
    busy = true;
    try {
      if (settings.autoRestart && attempts < 4) {
        if (!live(gateway)) {
          attempts++;
          await startGateway();
        }
        if (wanted && !live(router)) {
          attempts++;
          await startRouter();
        }
      }
      if (
        settings.checkHours &&
        Date.now() - checked > settings.checkHours * 3600000
      ) {
        await check();
        if (settings.autoUpdate && status().hasUpdate && wanted)
          await activate(false);
      }
    } catch (e) {
      fault = e.message;
    } finally {
      busy = false;
    }
  }, 15000);
} catch (e) {
  console.error(e.message);
  await stopChild(gateway);
  await stopChild(router);
  process.exit(1);
}
