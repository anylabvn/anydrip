// Fails loudly when a key in config/settings.schema.json has no path in the console.
// node tests/console/schema_paths.mjs
// A key is reachable only through its group; a group only through its area, which is the page
// #config/<area> and the section id "group-<group>" inside it.
import { readFile } from "node:fs/promises";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");
const schema = JSON.parse(await readFile(path.join(root, "config/settings.schema.json"), "utf8"));

const areas = new Map((schema.areas || []).map((area) => [area.id, area]));
const groups = new Map(schema.groups.map((group) => [group.id, group]));
const problems = [];

for (const area of areas.values()) {
  if (!area.id || !area.title) problems.push(`area ${JSON.stringify(area.id)} needs an id and a title`);
}
for (const group of groups.values()) {
  if (!areas.has(group.area)) problems.push(`group ${group.id}: area ${group.area} is not in schema.areas, so #config/${group.area} would not exist`);
  if (!group.title) problems.push(`group ${group.id}: needs a title`);
}
const seen = new Set();
for (const spec of schema.settings) {
  if (seen.has(spec.key)) problems.push(`${spec.key}: two settings share this key`);
  seen.add(spec.key);
  const group = groups.get(spec.group);
  if (!group) problems.push(`${spec.key}: group ${spec.group} is not in schema.groups, so the key has no place on the page`);
  else if (!areas.has(group.area)) problems.push(`${spec.key}: group ${spec.group} has no area, so the key has no page`);
  if (!spec.label) problems.push(`${spec.key}: needs a label`);
}
for (const group of groups.values()) {
  if (!schema.settings.some((spec) => spec.group === group.id)) problems.push(`group ${group.id}: holds no setting, so its heading would be empty`);
}

if (problems.length) {
  console.error(problems.join("\n"));
  console.error(`console path check failed: ${problems.length} key(s) or group(s) cannot be reached`);
  process.exit(1);
}
const counts = [...areas.keys()].map((id) => `${id} ${schema.settings.filter((spec) => groups.get(spec.group).area === id).length}`).join(", ");
console.log(`console path check ok: ${schema.settings.length} keys in ${groups.size} groups over ${areas.size} areas (${counts})`);
