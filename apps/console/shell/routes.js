// Address form: #page/argument/argument?name=value
export function parseHash(hash = location.hash) {
  const [path, query = ""] = hash.replace(/^#\/?/, "").split("?");
  const [page = "", ...args] = path.split("/").map((part) => { try { return decodeURIComponent(part); } catch { return part; } });
  return { page: page || "overview", args: args.filter(Boolean), query: new URLSearchParams(query) };
}
export function hashFor(page, args = [], query = {}) {
  const tail = new URLSearchParams(Object.entries(query).filter(([, value]) => value != null && value !== "")).toString();
  return "#" + [page, ...args].map(encodeURIComponent).join("/") + (tail ? "?" + tail : "");
}
export const traceHref = (id) => (id ? hashFor("trace", [id]) : null);
export const eventsHref = (filter) => hashFor("events", [], filter);
export const fleetHref = (id) => hashFor("fleets", [id]);
export const configHref = (area, query) => hashFor("config", [area], query);
