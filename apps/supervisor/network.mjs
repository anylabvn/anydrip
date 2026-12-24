import { createServer as socketServer, createConnection, isIP } from "node:net";
import { once } from "node:events";
import { readFile } from "node:fs/promises";
const loopback = "127.0.0.1";
const defaults = JSON.parse(
  await readFile(new URL("../../config/defaults.json", import.meta.url)),
);
function validate(c) {
  const ports = [c.adminPort, c.routerPort, c.gatewayPort];
  if (
    Object.keys(c).some((k) => !Object.hasOwn(defaults, k)) ||
    Object.keys(defaults).some((k) => typeof defaults[k] !== typeof c[k]) ||
    new Set(ports).size !== 3 ||
    ports.some((n) => !Number.isInteger(n) || n < 1 || n > 65535) ||
    !isIP(c.listen) ||
    !Number.isInteger(c.connections) ||
    c.connections < 1 ||
    c.connections > 1024 ||
    !Number.isInteger(c.checkHours) ||
    c.checkHours < 0 ||
    c.checkHours > 720 ||
    (c.prefix && !/^\/[a-zA-Z0-9_-]+(\/[a-zA-Z0-9_-]+)*$/.test(c.prefix)) ||
    (c.probe &&
      (!/^https?:\/\/[^@?#\s]+$/.test(c.probe) || !URL.canParse(c.probe)))
  )
    throw Error("Invalid network or update settings");
  return c;
}
async function free(port, host = loopback) {
  // Windows can allow a more-specific bind over a wildcard listener.
  // Test the effective route too. Never send application data to an occupied port.
  const occupied = await new Promise((resolve) => {
    const client = createConnection({
      host: host === "0.0.0.0" ? loopback : host === "::" ? "::1" : host,
      port,
    });
    const finish = (busy) => {
      client.destroy();
      resolve(busy);
    };
    client.once("connect", () => finish(true));
    client.once("error", (e) => finish(e.code !== "ECONNREFUSED"));
    client.setTimeout(1500, () => finish(true));
  });
  if (occupied) throw Error("Port unavailable " + port);
  const check = socketServer();
  check.listen({ host, port, exclusive: true });
  try {
    await once(check, "listening");
  } catch {
    throw Error("Port unavailable " + port);
  }
  await new Promise((resolve) => check.close(resolve));
}
// Only resolve conflicts for an unconfigured instance. Never move a port the user saved.
async function firstRunPorts(c) {
  const assigned = new Set();
  const select = async (first, host = loopback) => {
    for (let i = first; i <= Math.min(first + 100, 65535); i++) {
      if (assigned.has(i)) continue;
      try {
        await free(i, host);
        assigned.add(i);
        return i;
      } catch {}
    }
    throw Error("No available listener");
  };
  const gatewayPort = await select(c.gatewayPort, c.listen);
  const adminPort = await select(c.adminPort);
  const routerPort = await select(c.routerPort);
  return { ...c, gatewayPort, routerPort, adminPort };
}
export { loopback, defaults, validate, free, firstRunPorts };
