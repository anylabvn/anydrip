import { api } from "../lib/api.js";
import { label } from "../lib/labels.js";
import { brokenRules, checkValue, same } from "./validate.js";

// Unsaved edits survive page changes and reloads of this browser tab.
const STORAGE = "anydrip.draft";
const listeners = new Set();
const edits = new Map(Object.entries(readStored()));
const serverErrors = new Map();
let specs = new Map(), values = null, loading = null;

function readStored() {
  try { return JSON.parse(sessionStorage.getItem(STORAGE)) || {}; } catch { return {}; }
}
function changed() {
  if (edits.size) sessionStorage.setItem(STORAGE, JSON.stringify(Object.fromEntries(edits)));
  else sessionStorage.removeItem(STORAGE);
  for (const listener of listeners) listener();
}
function withAreas(schema) {
  const ids = [...new Set(schema.groups.map((group) => group.area))];
  return { ...schema, areas: schema.areas || ids.map((id) => ({ id, title: label("area", id) })) };
}
function acceptValues(next) {
  values = next;
  for (const [key, value] of edits) if (!specs.has(key) || same(value, values[key])) edits.delete(key);
}

// Reads schema and values once; force re-reads the values, for example after a save elsewhere.
export function loadSettings(force = false) {
  if (values && !force) return Promise.resolve();
  loading ??= (async () => {
    try {
      const [schema, settings] = await Promise.all([draft.schema || api("schema"), api("settings")]);
      if (!draft.schema) {
        draft.schema = withAreas(schema);
        specs = new Map(draft.schema.settings.map((spec) => [spec.key, spec]));
      }
      acceptValues(settings.values);
      changed();
    } finally {
      loading = null;
    }
  })();
  return loading;
}

export const draft = {
  schema: null,
  get ready() { return values !== null; },
  subscribe(listener) { listeners.add(listener); return () => listeners.delete(listener); },
  spec: (key) => specs.get(key),
  areaOf: (key) => draft.schema.groups.find((group) => group.id === specs.get(key)?.group)?.area,
  saved: (key) => values?.[key],
  current: (key) => (edits.has(key) ? edits.get(key) : values?.[key]),
  isEdited: (key) => edits.has(key),
  isDefault: (key) => same(draft.current(key), specs.get(key).default),
  set(key, value) {
    serverErrors.delete(key);
    if (same(value, values[key])) edits.delete(key);
    else edits.set(key, value);
    changed();
  },
  setMany(patch) {
    for (const [key, value] of Object.entries(patch)) {
      serverErrors.delete(key);
      if (same(value, values[key])) edits.delete(key);
      else edits.set(key, value);
    }
    changed();
  },
  revert(key) {
    edits.delete(key);
    serverErrors.delete(key);
    changed();
  },
  revertMany(keys) {
    let any = false;
    for (const key of keys) {
      if (edits.delete(key)) any = true;
      if (serverErrors.delete(key)) any = true;
    }
    if (any) changed();
  },
  clear() {
    edits.clear();
    serverErrors.clear();
    changed();
  },
  changes: () => (values ? [...edits].filter(([key]) => specs.has(key)).map(([key, after]) => ({ key, spec: specs.get(key), before: values[key], after })) : []),
  countIn: (area) => draft.changes().filter((change) => draft.areaOf(change.key) === area).length,
  // Every problem by key: own value first, then rules between two values, then the server's answer.
  errors() {
    const found = new Map(serverErrors);
    if (!values) return found;
    for (const rule of brokenRules(draft.schema.rules, draft.current)) {
      const target = edits.has(rule.right) && !edits.has(rule.left) ? rule.right : rule.left;
      found.set(target, rule.message);
    }
    for (const [key, value] of edits) {
      const problem = specs.has(key) && checkValue(specs.get(key), value);
      if (problem) found.set(key, problem);
    }
    return found;
  },
  async save() {
    const patch = {}, reset = [];
    for (const { key, after, spec } of draft.changes()) {
      if (same(after, spec.default)) reset.push(key);
      else patch[key] = after;
    }
    serverErrors.clear();
    try {
      // One call, so either every change is accepted or none is.
      const result = await api("settings", { ...(Object.keys(patch).length ? { values: patch } : {}), ...(reset.length ? { reset } : {}) });
      acceptValues(result.values);
      changed();
      return result.runtime;
    } catch (error) {
      // The values are stored by then; only the process manager did not hear about them.
      if (error.code === "runtime_unavailable") await loadSettings(true);
      if (error.field && specs.has(error.field)) serverErrors.set(error.field, error.message);
      changed();
      throw error;
    }
  },
};
