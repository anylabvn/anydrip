// Repeats a read while a page is open. A failure is reported once per change, the next turn tries again.
// While the tab is hidden the timer stops; coming back runs a read at once so the page is never stale.
export function every(intervalMs, read) {
  let stopped = false, timer = 0, running = false;
  const schedule = () => {
    clearTimeout(timer);
    timer = 0;
    if (!stopped && !document.hidden) timer = setTimeout(turn, intervalMs);
  };
  async function turn() {
    if (stopped || document.hidden) return schedule();
    running = true;
    try {
      await read();
    } catch {
      // A failed read is reported by the page; the next turn tries again.
    } finally {
      running = false;
    }
    schedule();
  }
  const onVisibility = () => {
    if (stopped) return;
    if (document.hidden) clearTimeout(timer);
    else if (!running) turn();
  };
  document.addEventListener("visibilitychange", onVisibility);
  if (!document.hidden) turn();
  return () => {
    stopped = true;
    clearTimeout(timer);
    document.removeEventListener("visibilitychange", onVisibility);
  };
}
