#!/usr/bin/env python3
"""Fail when the settings schema and the code that reads it disagree."""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCES = {".cpp", ".hpp", ".mjs"}
# The console renders the schema generically, so naming a key there is not "using" it.
SKIPPED = ("apps/console",)
# Request field paths reported in API errors that share a settings area name.
FIELD_PATHS = {"proxy.mode"}
# String literals that look like a key but name a file.
FILE_SUFFIXES = {"c", "cpp", "css", "dll", "exe", "h", "hpp", "js", "json", "mjs", "sqlite", "txt"}


def consistency(schema):
    errors = []
    groups = {group["id"]: group for group in schema["groups"]}
    areas = {area["id"] for area in schema["areas"]}
    errors += [f"{key}: unknown area" for key, group in groups.items() if group["area"] not in areas]
    settings = {}
    names = {}
    for spec in schema["settings"]:
        key = spec["key"]
        if key in settings:
            errors.append(f"{key}: duplicate key")
        settings[key] = spec
        for name in filter(None, (key, spec.get("legacy"))):
            if names.setdefault(name, key) != key:
                errors.append(f"{key}: name {name} also belongs to {names[name]}")
        for field in ("label", "description"):
            if not spec.get(field, "").strip():
                errors.append(f"{key}: missing {field}")
        group = groups.get(spec.get("group"))
        if not group:
            errors.append(f"{key}: unknown group")
        elif group["area"] != key.split(".")[0]:
            errors.append(f"{key}: prefix does not match the group area")
        kind, default = spec["type"], spec["default"]
        if kind == "integer":
            low, high = spec.get("min"), spec.get("max")
            if low is None or high is None or not low <= default <= high:
                errors.append(f"{key}: needs min <= default <= max")
            if low == 0 and not spec.get("zero"):
                errors.append(f"{key}: min 0 needs a 'zero' text")
        elif kind in ("enum", "set"):
            allowed = [option["value"] for option in spec.get("options", [])]
            chosen = default if kind == "set" else [default]
            if not allowed or any(value not in allowed for value in chosen):
                errors.append(f"{key}: default is not among the options")
        elif kind == "map" and not ("entry" in spec and spec.get("keyLabel")):
            errors.append(f"{key}: map needs entry and keyLabel")
        elif kind not in ("boolean", "string", "url", "map"):
            errors.append(f"{key}: unknown type {kind}")
    compare = {"<=": lambda a, b: a <= b, "<": lambda a, b: a < b, "!=": lambda a, b: a != b}
    for rule in schema.get("rules", []):
        sides = [settings.get(rule[side]) for side in ("left", "right")]
        if rule["op"] not in compare or any(not s or s["type"] != "integer" for s in sides):
            errors.append(f"rule {rule['left']} {rule['op']} {rule['right']}: invalid")
        elif not compare[rule["op"]](sides[0]["default"], sides[1]["default"] * rule.get("scale", 1)):
            errors.append(f"rule {rule['left']} {rule['op']} {rule['right']}: defaults break it")
    return errors


def sources():
    for base in ("components", "apps"):
        for path in sorted((ROOT / base).rglob("*")):
            relative = path.relative_to(ROOT).as_posix()
            if path.suffix in SOURCES and not relative.startswith(SKIPPED):
                yield relative, path.read_text(encoding="utf-8")


def usage(schema):
    keys = {spec["key"] for spec in schema["settings"]}
    areas = "|".join(sorted({key.split(".")[0] for key in keys}))
    literal = re.compile(rf"""(["'`])((?:{areas})\.[A-Za-z][A-Za-z0-9]*)\1""")
    used, errors = set(), []
    for relative, text in sources():
        for number, line in enumerate(text.splitlines(), 1):
            if line.lstrip().startswith(("#include", "import ")):
                continue
            # Drop a trailing comment; "://" inside a URL is not one.
            line = re.split(r"(?<![:\"'])//", line)[0]
            for match in literal.finditer(line):
                key = match.group(2)
                if key in keys:
                    used.add(key)
                elif key not in FIELD_PATHS and key.rsplit(".", 1)[1] not in FILE_SUFFIXES:
                    errors.append(f"{relative}:{number}: {key} is not in the schema")
    errors += [f"{key}: in the schema but never read" for key in sorted(keys - used)]
    return errors


def main():
    path = ROOT / "config" / "settings.schema.json"
    schema = json.loads(path.read_text(encoding="utf-8"))
    errors = consistency(schema) or usage(schema)
    for error in errors:
        print(error)
    if errors:
        print(f"settings check failed: {len(errors)} problem(s)")
        return 1
    print(f"settings check ok: {len(schema['settings'])} keys")
    return 0


if __name__ == "__main__":
    sys.exit(main())
