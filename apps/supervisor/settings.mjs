// Process settings of the supervisor. Definitions and defaults come from the one schema.
import { isIP } from "node:net";
import { existsSync } from "node:fs";
import { copyFile, readFile } from "node:fs/promises";

const schema = JSON.parse(
  await readFile(new URL("../../config/settings.schema.json", import.meta.url)),
);
export const owned = [
  "system.listen",
  "system.gatewayPort",
  "system.routerPort",
  "system.adminPort",
  "system.prefix",
  "system.connections",
  "system.startRouter",
  "system.openBrowser",
  "system.autoRestart",
  "system.autoUpdate",
  "system.updateCheckHours",
  "system.healthCheckSec",
  "system.restartLimit",
  "system.startTimeoutSec",
  "system.stopTimeoutSec",
  "system.drainTimeoutSec",
  "system.downloadTimeoutSec",
  "system.unpackTimeoutSec",
  "router.apiTimeoutMs",
];
const specs = new Map(schema.settings.map((spec) => [spec.key, spec]));

function check(key, value) {
  const spec = specs.get(key);
  const ok =
    spec.type === "integer"
      ? Number.isInteger(value) && value >= spec.min && value <= spec.max
      : spec.type === "boolean"
        ? typeof value === "boolean"
        : typeof value === "string" &&
          value.length <= (spec.maxLength ?? 2048) &&
          (spec.format !== "ip" || isIP(value) > 0) &&
          (spec.format !== "path" ||
            !value ||
            /^(\/[a-zA-Z0-9_.-]+)+$/.test(value));
  if (!ok) throw Error("Invalid setting " + key);
  return value;
}

// Keys owned by other processes and nulls (reset to default) are handled here.
export function apply(current, patch) {
  if (!patch || typeof patch !== "object" || Array.isArray(patch))
    throw Error("Invalid settings");
  const next = { ...current };
  for (const key of owned)
    if (Object.hasOwn(patch, key))
      next[key] =
        patch[key] === null ? specs.get(key).default : check(key, patch[key]);
  for (const rule of schema.rules)
    if (rule.op === "!=" && next[rule.left] === next[rule.right])
      throw Error(rule.message);
  return next;
}

export const defaults = Object.fromEntries(
  owned.map((key) => [key, specs.get(key).default]),
);
export const needsRestart = (before, after) =>
  owned.some((key) => specs.get(key).restart && before[key] !== after[key]);

// Reads runtime.json, renaming old keys. The old file is copied aside before it is replaced.
export async function load(file) {
  if (!existsSync(file))
    return { settings: { ...defaults }, legacyProbe: "", fresh: true };
  const stored = JSON.parse(await readFile(file));
  const patch = {};
  let legacy = false;
  for (const key of owned) {
    const old = specs.get(key).legacy;
    if (Object.hasOwn(stored, key)) patch[key] = stored[key];
    else if (old && Object.hasOwn(stored, old)) {
      patch[key] = stored[old];
      legacy = true;
    }
  }
  if (legacy && !existsSync(file + ".legacy"))
    await copyFile(file, file + ".legacy");
  return {
    settings: apply(defaults, patch),
    legacyProbe: stored.legacyProbe ?? stored.probe ?? "",
    fresh: false,
  };
}
