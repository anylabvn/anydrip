import { once } from "node:events";
import { setTimeout as sleep } from "node:timers/promises";

// Time a child gets to exit after a polite signal before it is forced.
const killWaitMs = 4000;
const pollMs = 100,
  maxPollMs = 1000,
  healthRequestMs = 3000;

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
// Polling backs off while the child is still starting so a slow start is not hammered.
export async function ready(child, url, accepted, timeoutMs) {
  const deadline = Date.now() + timeoutMs;
  let delay = pollMs;
  while (live(child)) {
    const remaining = deadline - Date.now();
    if (remaining <= 0) break;
    try {
      const r = await fetch(url, {
        redirect: "manual",
        signal: AbortSignal.timeout(Math.min(healthRequestMs, remaining)),
      });
      await r.body?.cancel();
      if (accepted.includes(r.status) && live(child)) return;
    } catch {}
    if (!live(child)) break;
    const wait = Math.min(delay, Math.max(0, deadline - Date.now()));
    if (wait > 0) await sleep(wait);
    delay = Math.min(delay * 2, maxPollMs);
  }
  await stopChild(child);
  throw Error("Startup health check failed " + new URL(url).port);
}
