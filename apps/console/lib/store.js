import { api } from "./api.js";

const POLL_MS = 1000;
const listeners = new Set();
export const store = { snapshot: null, connected: null, readAt: 0, lostAt: 0, message: "" };

export const subscribe = (listener) => { listeners.add(listener); return () => listeners.delete(listener); };
const publish = () => { for (const listener of listeners) listener(store); };

let running = false;
export async function refresh() {
  if (running) return;
  running = true;
  try {
    store.snapshot = await api("monitor");
    store.connected = true;
    store.readAt = Date.now();
    store.lostAt = 0;
    store.message = "";
  } catch (error) {
    if (store.connected !== false) store.lostAt = Date.now();
    store.connected = false;
    store.message = error.message;
  } finally {
    running = false;
  }
  publish();
}
export function startPolling() {
  refresh();
  setInterval(() => { if (!document.hidden) refresh(); }, POLL_MS);
  document.addEventListener("visibilitychange", () => { if (!document.hidden) refresh(); });
}
