// Which 9Router release is active, its data snapshot, updates and rollback.
import { randomUUID } from "node:crypto";
import { existsSync } from "node:fs";
import { cp, readFile } from "node:fs/promises";
import path from "node:path";
import { install, latest, newer, pinned, atomic, version } from "./releases.mjs";

export async function createReleases({ state, router, gateway, settings }) {
  const releases = path.join(state, "releases");
  const manifest = path.join(state, "active.json");
  let record = existsSync(manifest)
    ? JSON.parse(await readFile(manifest))
    : { active: { ...pinned, data: randomUUID() }, previous: null };
  let available = null,
    checked = 0;

  const database = (slot) => {
    if (!version(slot.version) || !/^[a-f0-9-]{36}$/.test(slot.data))
      throw Error("Invalid release state");
    return path.join(state, "router", slot.data);
  };
  const startRouter = (slot = record.active) =>
    router.start(slot, database(slot));
  const hasUpdate = () =>
    !!available && newer(available.version, record.active.version);

  async function check() {
    checked = Date.now();
    available = await latest(settings()["system.downloadTimeoutSec"] * 1000);
  }

  // Returns false when already current. A failed switch restarts the previous release.
  async function activate(rollback) {
    if (!rollback) await check();
    const previous = record.active;
    const slot = rollback
      ? record.previous
      : { ...available, data: randomUUID() };
    if (!slot) throw Error("No rollback snapshot");
    if (!rollback && !newer(slot.version, previous.version)) return false;
    await install(releases, slot, router.installOptions());
    await gateway.drained(async () => {
      await router.stop();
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
      } catch (e) {
        await router.stop();
        await startRouter(previous);
        throw e;
      }
    });
    return true;
  }

  const configured = () => path.join(database(record.active), "configured");
  return {
    check,
    activate,
    startRouter,
    hasUpdate,
    save: () => atomic(manifest, record),
    setupNeeded: () => !existsSync(configured()),
    markConfigured: () => atomic(configured(), true),
    due: () => {
      const hours = settings()["system.updateCheckHours"];
      return hours > 0 && Date.now() - checked > hours * 3600000;
    },
    describe: () => ({
      version: record.active.version,
      previous: record.previous?.version,
      latest: available?.version,
      hasUpdate: hasUpdate(),
      checked,
    }),
  };
}
