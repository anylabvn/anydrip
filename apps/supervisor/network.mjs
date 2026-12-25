import { createServer, createConnection } from "node:net";
import { once } from "node:events";

export const loopback = "127.0.0.1";
// A local connect either answers at once or the port is held by something stuck.
const occupiedProbeMs = 1500;
// How many ports above the default a first run may try.
const firstRunSpan = 100;

export async function free(port, host = loopback) {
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
    client.setTimeout(occupiedProbeMs, () => finish(true));
  });
  if (occupied) throw Error("Port unavailable " + port);
  const check = createServer();
  check.listen({ host, port, exclusive: true });
  try {
    await once(check, "listening");
  } catch {
    throw Error("Port unavailable " + port);
  }
  await new Promise((resolve) => check.close(resolve));
}

// Only resolve conflicts for an unconfigured instance. Never move a port the user saved.
export async function firstRunPorts(settings) {
  const assigned = new Set();
  const select = async (first, host = loopback) => {
    for (let i = first; i <= Math.min(first + firstRunSpan, 65535); i++) {
      if (assigned.has(i)) continue;
      try {
        await free(i, host);
        assigned.add(i);
        return i;
      } catch {}
    }
    throw Error("No available listener");
  };
  const gateway = await select(
    settings["system.gatewayPort"],
    settings["system.listen"],
  );
  const admin = await select(settings["system.adminPort"]);
  const router = await select(settings["system.routerPort"]);
  return {
    ...settings,
    "system.gatewayPort": gateway,
    "system.adminPort": admin,
    "system.routerPort": router,
  };
}
