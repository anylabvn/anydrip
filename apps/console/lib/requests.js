import { api } from "./api.js";
import { every } from "./poll.js";

// The live list holds only requests still in progress, so finished ones are read back from their last event.
const READ_MS = 2000, EVENTS = 400;
const finals = { completed: "done", failed: "failed", cancelled: "cancelled", rejected: "rejected" };
const live = { active: "sending", retry: "retry", queued: "queued" };
export const isRunning = (row) => ["sending", "streaming", "retry", "queued"].includes(row.state);

const common = (row, at) => ({
  at, harness: row.harness, model: row.model, provider: row.provider, queuedMs: row.waitMs, elapsedMs: row.totalMs, attempts: row.attempt,
  ttfbMs: row.ttfbMs > 0 ? row.ttfbMs : null, status: row.status || null,
});
export function finishedRequests(events) {
  return events.filter((row) => row.trace && row.stage !== "upstream" && finals[row.event])
    .map((row) => ({ ...common(row, row.at - row.totalMs), id: row.trace, state: finals[row.event], error: row.error || null }));
}
function liveRequests(snapshot) {
  return (snapshot?.input?.requests || []).map((row) => ({
    ...common(row, snapshot.at - row.totalMs), id: row.id, state: row.state === "active" && row.committed ? "streaming" : live[row.state] || row.state, error: null,
  }));
}

// Feeds a page with running requests followed by finished ones; onRows is called after every read of either.
// onProblem receives the read error (or null once it succeeds) so a page can say finished rows are stale.
export function watchRequests(onRows, onProblem = null) {
  let finished = [], running = [];
  function publish() {
    const done = new Set(finished.map((row) => row.id));
    onRows(running.filter((row) => !done.has(row.id)).concat(finished));
  }
  const stop = every(READ_MS, async () => {
    try {
      finished = finishedRequests((await api("events", { filter: { area: "request" }, limit: EVENTS })).rows);
      onProblem?.(null);
    } catch (error) {
      onProblem?.(error.offline ? null : error);
      throw error;
    }
    publish();
  });
  return { update(snapshot) { running = liveRequests(snapshot); publish(); }, stop };
}
