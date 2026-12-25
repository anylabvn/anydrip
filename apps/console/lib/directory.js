import { api } from "./api.js";
import { every } from "./poll.js";

// Fleets with their members, shared by every page that has to turn an id or address into a member name.
const READ_MS = 2000;
const listeners = new Set();
export const directory = { fleets: null, problem: "", members: new Map(), byProxy: new Map(), byConnection: new Map() };

export const onDirectory = (listener) => { listeners.add(listener); return () => listeners.delete(listener); };

export async function readDirectory() {
  try {
    directory.fleets = (await api("fleets", { action: "list" })).fleets;
    directory.problem = "";
  } catch (error) {
    if (!error.offline) directory.problem = "Không đọc được: " + error.message;
    for (const listener of listeners) listener();
    return;
  }
  for (const map of [directory.members, directory.byProxy, directory.byConnection]) map.clear();
  for (const fleet of directory.fleets) for (const member of fleet.members) {
    const entry = { id: member.id, name: member.name, fleet: fleet.id };
    directory.members.set(member.id, entry);
    if (member.proxy) directory.byProxy.set(proxyAddress(member.proxy), entry);
    if (member.connectionId) directory.byConnection.set(member.connectionId, entry);
  }
  for (const listener of listeners) listener();
}
export const startDirectory = () => every(READ_MS, readDirectory);

// Shows where a proxy is without its user name and password.
export function proxyAddress(url) {
  return String(url || "").replace(/^[a-z0-9]+:\/\//i, "").replace(/^.*@/, "").replace(/\/$/, "");
}
export const proxyScheme = (url) => (/^([a-z0-9]+):\/\//i.exec(url || "")?.[1] || "").toUpperCase();
export const proxyCell = (url) => ({ text: proxyAddress(url), mono: true, title: [proxyScheme(url), proxyAddress(url)].filter(Boolean).join(" ") });

// The provider of a request or event is a member id, or the plain name of a provider made in 9Router.
export function findMember(provider) {
  const id = String(provider || "");
  return directory.members.get(id) || directory.members.get(id.replace(/^ad-/, "")) || null;
}
export const memberName = (provider) => findMember(provider)?.name || provider || null;
