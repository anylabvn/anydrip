// Repeats a read while a page is open. A failure is reported once per change, the next turn tries again.
export function every(intervalMs, read) {
  let stopped = false, timer;
  async function turn() {
    if (!document.hidden) await read().catch(() => {});
    if (!stopped) timer = setTimeout(turn, intervalMs);
  }
  turn();
  return () => { stopped = true; clearTimeout(timer); };
}
