// Lifecycle of both children and the actions the console can ask for.
import { existsSync } from "node:fs";
import { readFile } from "node:fs/promises";
import path from "node:path";
import { apply, needsRestart } from "./settings.mjs";
import { free } from "./network.mjs";
import { atomic } from "./releases.mjs";

// Lets the reply reach the console before the gateway that relays it is restarted.
const replyFlushMs = 500;

export function createRuntime({ context, router, gateway, releases }) {
  const settings = () => context.settings;
  const sessionFile = path.join(path.dirname(context.file), "router-session.json");
  const validSession = (value) =>
    typeof value === "string" &&
    value.startsWith("auth_token=") &&
    !/[\r\n;]/.test(value);
  async function loadSession() {
    try {
      if (!existsSync(sessionFile)) return "";
      const stored = JSON.parse(await readFile(sessionFile, "utf8"));
      return validSession(stored?.session) ? stored.session : "";
    } catch {
      return "";
    }
  }
  async function saveSession(cookie) {
    if (validSession(cookie)) await atomic(sessionFile, { session: cookie });
  }
  let wanted = context.settings["system.startRouter"],
    busy = false,
    fault = "",
    session = "",
    managerURL = "",
    restarts = 0;

  const startGateway = () =>
    gateway.start({ routerURL: router.url(), managerURL, session });
  const persist = () =>
    atomic(context.file, {
      ...context.settings,
      ...(context.legacyProbe && { legacyProbe: context.legacyProbe }),
    });

  async function checkPorts(next) {
    const old = settings();
    const moved = (key) => next[key] !== old[key];
    if (
      moved("system.gatewayPort") ||
      moved("system.listen") ||
      !gateway.running()
    )
      await free(next["system.gatewayPort"], next["system.listen"]);
    if (moved("system.routerPort") || !router.running())
      await free(next["system.routerPort"]);
    if (moved("system.adminPort") || !gateway.running())
      await free(next["system.adminPort"]);
  }

  // Restarts whatever the change touches and restores the old settings if that fails.
  async function restartWith(next) {
    const old = settings();
    const moved = next["system.routerPort"] !== old["system.routerPort"];
    await gateway.stop();
    if (moved) await router.stop();
    context.settings = next;
    try {
      if (moved && wanted) await releases.startRouter();
      await startGateway();
      await persist();
    } catch (e) {
      await gateway.abort();
      if (moved) await router.stop();
      context.settings = old;
      if (moved && wanted) await releases.startRouter();
      await startGateway();
      throw e;
    }
  }

  const status = () => ({
    managed: true,
    settings: settings(),
    ...releases.describe(),
    running: router.running(),
    busy,
    fault,
    setup: releases.setupNeeded(),
  });

  async function save(patch, forceRestart) {
    const next = apply(settings(), patch);
    if (!forceRestart && !needsRestart(settings(), next)) {
      context.settings = next;
      await persist();
      return null;
    }
    await checkPorts(next);
    setTimeout(
      () =>
        restartWith(next)
          .catch((e) => {
            fault = e.message;
          })
          .finally(() => {
            busy = false;
          }),
      replyFlushMs,
    );
    return { restarting: true, adminPort: next["system.adminPort"] };
  }

  async function act(q) {
    if (q.action === "status") return status();
    if (busy || context.closing) throw Error("Busy");
    busy = true;
    fault = "";
    let deferred = false;
    try {
      switch (q.action) {
        case "connect": {
          const setup = releases.setupNeeded();
          const cookie = await router.connect(q.password, setup);
          session = cookie;
          try {
            await saveSession(cookie);
          } catch (e) {
            fault = e.message;
          }
          if (setup) await releases.markConfigured();
          return { session, connected: true };
        }
        case "check":
          await releases.check();
          break;
        case "update":
        case "rollback":
          if (await releases.activate(q.action === "rollback")) wanted = true;
          break;
        case "stop":
          await gateway.drained(async () => {
            wanted = false;
            await router.stop();
          });
          break;
        case "restart":
        case "start":
          await gateway.drained(async () => {
            wanted = true;
            await router.stop();
            await releases.startRouter();
          });
          break;
        case "save":
        case "restartGateway": {
          const restarting = await save(
            q.action === "save" ? q.body : {},
            q.action === "restartGateway",
          );
          deferred = !!restarting;
          if (restarting) return restarting;
          break;
        }
        default:
          throw Error("Unknown runtime command");
      }
      return status();
    } finally {
      if (!deferred) busy = false;
    }
  }

  // Moves the old probe address into the gateway's settings, once.
  async function adoptProbe() {
    if (!context.legacyProbe) return;
    try {
      await gateway.command("settings", {
        values: { "proxy.checkUrl": context.legacyProbe },
      });
      context.legacyProbe = "";
      await persist();
    } catch (e) {
      fault = e.message;
    }
  }

  async function watch() {
    if (busy || context.closing) return;
    busy = true;
    try {
      const c = settings();
      const mayRestart = () =>
        c["system.autoRestart"] && restarts < c["system.restartLimit"];
      if (!gateway.running() && mayRestart()) {
        restarts++;
        await startGateway();
      }
      if (wanted && !router.running() && mayRestart()) {
        restarts++;
        await releases.startRouter();
      }
      if (releases.due()) {
        await releases.check();
        if (c["system.autoUpdate"] && releases.hasUpdate() && wanted)
          await releases.activate(false);
      }
    } catch (e) {
      fault = e.message;
    } finally {
      busy = false;
    }
  }

  // Scheduled one at a time so a changed interval applies to the next round.
  function schedule() {
    setTimeout(async () => {
      await watch();
      if (!context.closing) schedule();
    }, settings()["system.healthCheckSec"] * 1000);
  }

  async function start(url) {
    managerURL = url;
    session = await loadSession();
    await checkPorts(settings());
    await persist();
    await releases.save();
    if (wanted) await releases.startRouter();
    await startGateway();
    await adoptProbe();
    schedule();
  }

  return { act, start };
}
