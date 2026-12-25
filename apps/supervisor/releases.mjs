import { createHash, randomUUID } from "node:crypto";
import { execFile } from "node:child_process";
import { promisify } from "node:util";
import { existsSync } from "node:fs";
import { mkdir, readFile, writeFile, rename } from "node:fs/promises";
import path from "node:path";
import { fileURLToPath } from "node:url";

const run = promisify(execFile);
const root = fileURLToPath(new URL("../../", import.meta.url));
const registry = "https://registry.npmjs.org/9router";
export const pinned = JSON.parse(
  await readFile(new URL("../../config/release.json", import.meta.url)),
);
export const version = (s) =>
  typeof s === "string" && /^\d+\.\d+\.\d+$/.test(s);
export const newer = (a, b) => a.localeCompare(b, "en", { numeric: true }) > 0;
export async function atomic(file, data) {
  const tmp = file + "." + randomUUID() + ".tmp";
  await writeFile(tmp, JSON.stringify(data, null, 2), { mode: 0o600 });
  await rename(tmp, file);
}
// Upper bounds on what is accepted from the registry.
const metadataLimit = 1024 * 1024,
  archiveLimit = 64 * 1024 * 1024;
async function download(url, max, timeoutMs) {
  const response = await fetch(url, {
    redirect: "error",
    signal: AbortSignal.timeout(timeoutMs),
  });
  if (!response.ok) throw Error("Upstream HTTP " + response.status);
  const chunks = [];
  let size = 0;
  for await (const part of response.body) {
    size += part.length;
    if (size > max) throw Error("Release size limit");
    chunks.push(part);
  }
  return Buffer.concat(chunks);
}
export async function latest(downloadMs) {
  const item = JSON.parse(
    await download(registry + "/latest", metadataLimit, downloadMs),
  );
  if (
    item.name !== "9router" ||
    !version(item.version) ||
    !item.dist.integrity?.startsWith("sha512-")
  )
    throw Error("Unexpected upstream metadata");
  return { version: item.version, integrity: item.dist.integrity };
}
export function verify(bytes, spec) {
  if (
    !version(spec.version) ||
    "sha512-" + createHash("sha512").update(bytes).digest("base64") !==
      spec.integrity
  )
    throw Error("Release checksum mismatch");
}
export async function archive(folder, spec, downloadMs) {
  const name = "9router-" + spec.version + ".tgz";
  const src = path.join(root, "embedded", name),
    dest = path.join(folder, name);
  await mkdir(folder, { recursive: true });
  const file = existsSync(src) ? src : dest;
  if (existsSync(file)) verify(await readFile(file), spec);
  else {
    const data = await download(
      registry + "/-/" + name,
      archiveLimit,
      downloadMs,
    );
    verify(data, spec);
    await writeFile(dest + ".part", data);
    await rename(dest + ".part", dest);
  }
  return file;
}
export async function install(directory, spec, { downloadMs, unpackMs }) {
  if (!version(spec.version)) throw Error("Invalid version");
  const target = path.join(directory, spec.version);
  const entry = path.join(target, "package", "app", "server.js");
  if (existsSync(entry)) {
    const receipt = JSON.parse(
      await readFile(path.join(target, "receipt.json")),
    );
    if (receipt.integrity !== spec.integrity)
      throw Error("Unrecognized local release");
    return entry;
  }
  const file = await archive(directory, spec, downloadMs);
  const stage = path.join(directory, "staging-" + randomUUID());
  await mkdir(stage);
  const tar =
    process.platform === "win32"
      ? path.join(process.env.SystemRoot, "System32", "tar.exe")
      : "tar";
  const opts = {
    windowsHide: true,
    maxBuffer: 8 * 1024 * 1024,
    timeout: unpackMs,
  };
  const { stdout } = await run(tar, ["-tf", file], opts);
  if (
    stdout
      .trim()
      .split(/\r?\n/)
      .some(
        (p) =>
          !p.startsWith("package/") ||
          p.includes("\\") ||
          p.includes(":") ||
          p.split("/").includes(".."),
      )
  )
    throw Error("Unsafe archive path");
  await run(
    tar,
    [
      "-xf",
      file,
      "-C",
      stage,
      "--exclude",
      "package/app/cli/.build-home",
      "package/app",
      "package/LICENSE",
      "package/package.json",
    ],
    opts,
  );
  const meta = JSON.parse(
    await readFile(path.join(stage, "package", "package.json")),
  );
  if (
    meta.name !== "9router" ||
    meta.version !== spec.version ||
    !existsSync(path.join(stage, "package", "app", "server.js"))
  )
    throw Error("Incompatible 9Router layout");
  await atomic(path.join(stage, "receipt.json"), spec);
  await rename(stage, target);
  return entry;
}
