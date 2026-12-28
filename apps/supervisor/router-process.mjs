// The private 9Router child: isolated data directory, minimal environment, health check.
import { spawn } from "node:child_process";
import { existsSync } from "node:fs";
import { mkdir } from "node:fs/promises";
import path from "node:path";
import { ready, stopChild, live } from "./child-process.mjs";
import { free, loopback } from "./network.mjs";
import { install } from "./releases.mjs";

const inherited = [
  "PATH",
  "SystemRoot",
  "TEMP",
  "TMP",
  "ComSpec",
  "PATHEXT",
  "LOCALAPPDATA",
  "WINDIR",
  "LANG",
];
// 9Router rejects shorter passwords; the upper bound keeps the request small.
const passwordLength = { min: 8, max: 256 };
const loginTimeoutMs = (settings) => settings["router.apiTimeoutMs"];

export function createRouter({ releases, bootstrap, settings }) {
  let child = null;
  const url = () => `http://${loopback}:${settings()["system.routerPort"]}`;
  const installOptions = () => ({
    downloadMs: settings()["system.downloadTimeoutSec"] * 1000,
    unpackMs: settings()["system.unpackTimeoutSec"] * 1000,
  });

  async function start(slot, data) {
    const entry = await install(releases, slot, installOptions());
    const port = settings()["system.routerPort"];
    const cold = !existsSync(path.join(data, "configured"));
    await free(port);
    await mkdir(data, { recursive: true });
    const env = {
      PORT: String(port),
      HOSTNAME: loopback,
      DATA_DIR: data,
      APPDATA: data,
      HOME: data,
      USERPROFILE: data,
      INITIAL_PASSWORD: bootstrap,
      NEXT_TELEMETRY_DISABLED: "1",
    };
    for (const k of inherited) if (process.env[k]) env[k] = process.env[k];
    const custom = path.join(path.dirname(entry), "custom-server.js");
    child = spawn(process.execPath, [existsSync(custom) ? custom : entry], {
      env,
      cwd: path.dirname(entry),
      windowsHide: true,
      stdio: "ignore",
    });
    const limit = settings()["system.startTimeoutSec"] * 1000;
    // A cold data directory makes 9Router initialize on first start; on a loaded machine
    // both cold and warm starts can take longer than the normal health-check timeout.
    const grace = cold ? Math.min(limit * 5, 120_000) : Math.min(limit * 2, 60_000);
    const deadline = Date.now() + limit + grace;
    await ready(child, url() + "/api/settings", [200, 401], Math.max(1000, deadline - Date.now()));
    await ready(child, url() + "/dashboard", [200, 302, 307, 308], Math.max(limit, deadline - Date.now()));
  }

  async function request(route, method, body, cookie) {
    return fetch(url() + route, {
      method,
      redirect: "error",
      headers: {
        "Content-Type": "application/json",
        ...(cookie && { Cookie: cookie }),
      },
      body: JSON.stringify(body),
      signal: AbortSignal.timeout(loginTimeoutMs(settings())),
    });
  }

  async function login(password) {
    const r = await request("/api/auth/login", "POST", { password });
    const cookie = r.headers.get("set-cookie")?.split(";")[0];
    if (!r.ok || !cookie) throw Error("Dashboard authentication failed");
    return cookie;
  }

  // Returns a session cookie, first replacing the generated password when unconfigured.
  async function connect(password, setup) {
    if (
      !live(child) ||
      typeof password !== "string" ||
      password.length < passwordLength.min ||
      password.length > passwordLength.max
    )
      throw Error("Use 8–256 characters");
    if (setup) {
      const cookie = await login(bootstrap);
      const r = await request(
        "/api/settings",
        "PATCH",
        { newPassword: password },
        cookie,
      );
      if (!r.ok) throw Error("Password setup failed");
    }
    return login(password);
  }

  return {
    url,
    start,
    connect,
    installOptions,
    running: () => !!live(child),
    stop: () => stopChild(child),
    kill: () => live(child) && child.kill(),
  };
}
