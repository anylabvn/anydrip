// The launcher owns only its two children. It never finds or kills processes by port.
import { spawn } from "node:child_process";
import { randomBytes } from "node:crypto";
import { existsSync } from "node:fs";
import { mkdir } from "node:fs/promises";
import { fileURLToPath } from "node:url";
import path from "node:path";
import { load } from "./settings.mjs";
import { firstRunPorts } from "./network.mjs";
import { createRouter } from "./router-process.mjs";
import { createGateway } from "./gateway-process.mjs";
import { createReleases } from "./releases-state.mjs";
import { createRuntime } from "./runtime.mjs";
import { listen } from "./manager.mjs";

const app = fileURLToPath(new URL("../../", import.meta.url));
const state = path.resolve(process.env.ANYDRIP_HOME || path.join(app, "state"));
const binary =
  process.env.ANYDRIP_BIN ||
  path.join(app, process.platform === "win32" ? "gateway.exe" : "anydrip");
const secret = () => randomBytes(32).toString("hex");

await mkdir(state, { recursive: true });
const file = path.join(state, "runtime.json");
const loaded = await load(file);
const context = {
  file,
  settings: loaded.settings,
  legacyProbe: loaded.legacyProbe,
  closing: false,
};
const settings = () => context.settings;
const router = createRouter({
  releases: path.join(state, "releases"),
  bootstrap: secret(),
  settings,
});
const gateway = createGateway({
  binary,
  state,
  stopKey: secret(),
  settings,
  onError: (message) => console.error(message),
});
const releases = await createReleases({ state, router, gateway, settings });
const runtime = createRuntime({ context, router, gateway, releases });
let manager = null;

async function shutdown(code = 0) {
  if (context.closing) return;
  context.closing = true;
  await gateway.stop();
  await router.stop();
  manager?.close();
  process.exit(code);
}
for (const signal of ["SIGTERM", "SIGINT", "SIGHUP", "SIGBREAK"])
  process.on(signal, () => shutdown());
process.on("exit", () => {
  gateway.kill();
  router.kill();
});

try {
  if (!existsSync(binary)) throw Error("Build gateway before starting");
  if (loaded.fresh) context.settings = await firstRunPorts(context.settings);
  await mkdir(path.join(state, "sources"), { recursive: true });
  manager = await listen(secret(), runtime.act);
  await runtime.start(manager.url);
  if (
    settings()["system.openBrowser"] &&
    process.platform === "win32" &&
    !process.env.ANYDRIP_HEADLESS
  )
    spawn("explorer.exe", [gateway.address()], {
      windowsHide: true,
      stdio: "ignore",
    }).unref();
} catch (e) {
  console.error(e.message);
  await shutdown(1);
}
