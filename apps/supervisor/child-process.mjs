import { once } from "node:events";
import { setTimeout as sleep } from "node:timers/promises";

// Time a child gets to exit after a polite signal before it is forced.
const killWaitMs = 4000;
const pollMs = 100,
  healthRequestMs = 1200;

export const live = (p) =>
  !!p && p.exitCode === null && p.signalCode === null;

export async function stopChild(child) {
  if (!live(child)) return;
  const done = once(child, "exit");
  child.kill();
  await Promise.race([done, sleep(killWaitMs, null, { ref: false })]);
  if (live(child)) {
    child.kill("SIGKILL");
    await done;
  }
}

// Waits until the child answers with one of the accepted statuses, else stops it.
export async function ready(child, url, accepted, timeoutMs) {
  const deadline = Date.now() + timeoutMs;
  while (live(child) && Date.now() < deadline) {
    try {
      const r = await fetch(url, {
        redirect: "manual",
        signal: AbortSignal.timeout(healthRequestMs),
      });
      await r.body?.cancel();
      if (accepted.includes(r.status) && live(child)) return;
    } catch {}
    await sleep(pollMs);
  }
  await stopChild(child);
  throw Error("Startup health check failed " + new URL(url).port);
}
