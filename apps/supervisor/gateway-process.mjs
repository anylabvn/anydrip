// The C++ gateway child and the few admin calls the supervisor makes on it.
import { spawn } from "node:child_process";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { setTimeout as sleep } from "node:timers/promises";
import { ready, stopChild, live } from "./child-process.mjs";
import { loopback } from "./network.mjs";
import { owned } from "./settings.mjs";

const commandTimeoutMs = 2500; // loopback control call
const drainPollMs = 200,
  exitPollMs = 100;

export function createGateway({ binary, state, stopKey, settings, onError }) {
  let child = null;
  const address = () => `http://${loopback}:${settings()["system.adminPort"]}`;

  async function command(op, args = {}) {
    const r = await fetch(address() + "/control", {
      method: "POST",
      headers: { "X-AnyDrip": "1", "Content-Type": "application/json" },
      signal: AbortSignal.timeout(commandTimeoutMs),
      body: JSON.stringify({ op, ...args }),
    });
    if (!r.ok) throw Error("Gateway unavailable");
    return r.json();
  }

  async function stop() {
    if (!live(child)) return;
    try {
      await command("runtime", { action: "shutdown-gateway", key: stopKey });
    } catch {}
    const deadline = Date.now() + settings()["system.stopTimeoutSec"] * 1000;
    while (live(child) && Date.now() < deadline) await sleep(exitPollMs);
    await stopChild(child);
  }

  async function start({ routerURL, managerURL, session }) {
    const c = settings();
    const args = [
      "--port",
      c["system.gatewayPort"],
      "--admin",
      c["system.adminPort"],
      "--listen",
      c["system.listen"],
      "--router",
      routerURL,
      "--state",
      state,
      "--ui",
      fileURLToPath(new URL("../console", import.meta.url)),
      "--sources",
      path.join(state, "sources"),
      "--connections",
      c["system.connections"],
    ];
    if (c["system.prefix"]) args.push("--prefix", c["system.prefix"]);
    // The supervisor owns these settings; the gateway must show and compare the same values.
    for (const key of owned) args.push("--set", `${key}=${JSON.stringify(c[key])}`);
    const env = {
      ...process.env,
      ANYDRIP_MANAGER: managerURL,
      ANYDRIP_SHUTDOWN: stopKey,
    };
    if (session) env.ANYDRIP_ROUTER_COOKIE = session;
    else delete env.ANYDRIP_ROUTER_COOKIE;
    delete env.ANYDRIP_ROUTER_TOKEN;
    child = spawn(binary, args.map(String), {
      env,
      windowsHide: true,
      stdio: ["ignore", "inherit", "inherit"],
    });
    child.on("error", () => onError("Cannot launch C++ gateway"));
    await ready(
      child,
      address() + "/",
      [200],
      c["system.startTimeoutSec"] * 1000,
    );
  }

  // Holds new work and waits for running requests before a disruptive step.
  async function drained(fn) {
    const input = async () => (await command("monitor")).input;
    const before = await input();
    if (!before.draining) await command("queue", { action: "drain" });
    try {
      const deadline = Date.now() + settings()["system.drainTimeoutSec"] * 1000;
      while (Date.now() < deadline) {
        const now = await input();
        if (!now.active && !now.queued) return await fn();
        await sleep(drainPollMs);
      }
      throw Error("Requests still active, retry later");
    } finally {
      if (!before.draining && live(child)) {
        await command("queue", { action: "resume" });
        if (before.paused) await command("queue", { action: "pause" });
      }
    }
  }

  return {
    address,
    command,
    start,
    stop,
    drained,
    running: () => !!live(child),
    abort: () => stopChild(child),
    kill: () => live(child) && child.kill(),
  };
}
