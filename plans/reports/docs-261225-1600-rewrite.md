# Docs and dead-file cleanup

Report at the path the delegating message gave. The session instructions also named
`plans/reports/docs-261225-1608-rewrite.md`; both were written and that duplicate was deleted, so this is
the only copy.

## Authority surfaces changed

- `README.md` — replaced. Old text described the pre-rewrite app (`config/defaults.json`,
  `config/gateway.json`, harness headers, `#settings?section=ingress`, managed provider profiles, `--port`
  defaults, `tests/lab` lab editor). New text: the request path, the fleet/proxy/supervisor model, the
  refusal policy, console page map, build/run/package commands, test entry points, safety boundary, and
  pointers to `config/settings.schema.json`, `contract.md`, `docs/architecture.md`.
- `docs/architecture.md` — replaced. Old text described removed code (`Pool`, `ui.js`, `components/`,
  `features/`, `services/`, `proxyRelay*` settings at their old names, `anydrip/N` slot sync, `recovery.rotateProxy`).
  New text: process boundary, component dependency table with the rule each boundary encodes, request path
  through the four hops, the fleet model, the two invariants (refusal is not breakage; a whole-group break
  waits), demand-driven proxy supply, CONNECT relay, immutable `Settings`, state/events, console, the ctest
  matrix, and known limits.
- `plans/261225-1343-goal-driven-rewrite/plan.md` — status line and phases table now carry a "State in the
  code" column. No acceptance criterion was marked achieved; the table records what exists, and says so.

## Removed

- `components/lab/` — deleted. It held only empty `include/anydrip/lab/` and `src/` directories, and no
  `CMakeLists.txt` referenced it (grep over root, component and app CMake files found nothing, so no build
  edit was needed).
- `summary.tmp.json` at repo root — deleted (old-app pool summary, 4.7 KB). It reappeared once at 17:59
  during another agent's run and was deleted again.

## Claims and evidence

| Claim | Evidence class |
| --- | --- |
| Request path `client -> input relay -> 9Router -> bridge -> output relay -> proxy` | read: `components/gateway/src/gateway.cpp`, `components/control/src/bridge.cpp` |
| 401/403 pause, 429 waits `max(rateLimitWaitSec, Retry-After)`, neither replaces | read: `components/control/src/fleet/health.cpp`, `fleet/replacement.cpp`, `fleet/binding.cpp`; unit cases in `tests/unit/control_lifecycle.hpp` |
| `fleet.onRefusal` is the only switch, default `wait` | read: `config/settings.schema.json:116`, `fleet/model.hpp` |
| Whole-group break waits and needs a direct `proxy.checkUrl` call | read: `fleet/replacement.cpp` (`groupBroke`, `checkAddressNeeded`), `src/reachability.cpp` |
| Proxy admission default `trusted-sources`, user block wins, hand-added entries still get checked | read: `components/proxy/src/supply_config.cpp`, `src/query.cpp`, `src/checks.cpp` |
| Loopback/private addresses dropped from fetched lists, trusted-loopback exception | **partly unverified**: `endpoint.cpp` implements the drop, but at 18:30 the trusted-loopback exception was mid-edit (`sources.cpp` calls `ingest(..., false, loopback)` with a 5-arg signature the header did not yet declare). Docs state the rule as the contract requires it, not as compiled |
| CONNECT relay is byte-opaque and fails closed without async-DNS curl | read: `network/src/tunnel/relay.cpp:29`, `tunnel/stats.cpp:29` |
| Admin listener is loopback-only, checks Host/Origin/`X-AnyDrip: 1` | read: `components/control/src/http.cpp` |
| Console page map (`#overview` … `#system`) | read: `apps/console/shell/tree.js`; smoke-run: fixture server served `/` and `/app.js` 200 and answered `monitor` |
| Admin op list | read: `components/control/src/ops/table.cpp` |
| Schema embedded at build, 119 keys, every key read somewhere | **run**: `python scripts/check_settings.py` → `settings check ok: 119 keys` |
| Component boundaries | **run**: `python scripts/check_architecture.py` → `7 component boundaries passed` |
| Build works from the README commands | **run**: `cmake -S . -B out/release -G Ninja -DCMAKE_BUILD_TYPE=Release`, `cmake --build out/release` → linked `anydrip.exe`, `launcher.exe`, all unit binaries |
| Packaging works | **run**: `python scripts/package.py out/work-docs <tmp>` → zip + folder; launched the packaged `AnyDrip.exe` headless against a temp `ANYDRIP_HOME`; console answered 200 on its admin port and `monitor` returned a snapshot |
| Test entry points listed in README | read CLI from each `__main__`: `fleet_runtime.py`, `provider_runtime.py`, `managed.py`, `harness.py`, `browser_check.py` |
| Supervisor split, release pin, SHA-512 verify, Job Object | read: `apps/supervisor/*.mjs`, `apps/launcher/launcher.cpp`, `config/release.json` |

Commands in the docs that I ran myself: `python scripts/deps.py`, the three CMake build commands,
`ctest`, `python scripts/check_architecture.py`, `python scripts/check_settings.py`,
`python scripts/package.py <dir>`, `out/<build>/anydrip.exe --help`, a standalone gateway run against a
temp state, and `node tests/console/fixture-server.mjs`.

## Validation results

- `ctest` on the final tree: **7 of 9 pass**. Failing: `control` (`tests/unit/control_lifecycle.hpp:174`,
  `fleet.replacements.size() == 1 && fleet.members.size() == 2`) and `proxy_relay`
  (`revoked in-progress setup sends no POST`). Both are in files being edited by other agents during this
  pass (`control_lifecycle.hpp` 18:23, `proxy_relay.py` 18:29); earlier in the pass the same two tests
  failed on different assertions, so the failures track in-flight edits rather than a settled defect.
  Not hidden: the docs do not claim a green suite.
- `proxy_relay` needs `OPENSSL_CONF` pointing at `C:/Program Files/Git/mingw64/etc/ssl/openssl.cnf` on this
  machine; without it the test's own `openssl req` fails. The README does not mention this because it is
  environment-specific, not a project fact.
- Markdown links and every referenced path were checked to exist (`README.md`, `docs/architecture.md`: 0
  broken). `out/build` appears nowhere in either doc.

## Docs impact

`README.md`, `docs/architecture.md`, `plans/261225-1343-goal-driven-rewrite/plan.md`. No other doc needed a
change. `docs/architecture.md` keeps no LOC tables, file trees or default values; it points at the schema,
the CMake files and the scripts that own those facts.

## Things I could not verify

1. **The fleet shape changed under this pass.** `contract.md` and `plan.md` were rewritten at ~17:20 to drop
   combos (one provider per fleet, no `combo.strategy`), but at 18:36 the code still has `Fleet::combo`,
   `planner.cpp` still plans combos (16 references) and `fleet-form.js` still asks for a combo name. The README
   therefore describes the fleet without naming a combo and points at `model.hpp`/`planner.cpp` for the shape,
   rather than restating either model.
2. **`docs/architecture.md` claim about connection URLs.** It says the app writes the bridge URL into the
   9Router connection; `fleet/planner.cpp:15` builds `bridgeBase + "/" + member.id + "/v1"` per member, which
   contradicts the new "one provider per fleet" contract. Stated at the level both agree on (the connection
   points at the loopback bridge) and left the per-member detail to the code.
3. **`fleet.onRefusal` default.** Schema and `model.hpp` both say `wait`; `plan.md`'s constraint text says
   "`replace`, default". I did not change either; the README follows the schema and the code.
4. **`tests/integration/managed.py`** still runs `dist/AnyDrip/AnyDrip.exe` (packaging path) and imports
   `tests/lab/harness.py`; it has not been ported to the fleet model. Listed under known limits.
5. **Trusted-loopback proxy exception** — see the table above; unverified at the time of writing because that
   code was mid-edit.
6. **Real 9Router 0.6.5, real proxies, a browser other than Chrome**: not exercised in this pass; the docs do
   not claim they were.

## Files touched

`README.md`, `docs/architecture.md`, `plans/261225-1343-goal-driven-rewrite/plan.md` (modified);
`components/lab/` (deleted, was empty), `summary.tmp.json` (deleted).

Status: DONE_WITH_CONCERNS
Summary: Both docs rewritten against source, build/package/console paths verified by running them, empty
`components/lab` and `summary.tmp.json` removed; the fleet shape in `contract.md`/`plan.md` changed mid-pass
while the code still carries combos, and two ctest tests fail on other agents' in-flight edits.
Concerns/Blockers: Docs describe the fleet without committing to the combo or no-combo model; re-read
`fleet/model.hpp`, `fleet/planner.cpp` and `fleet-form.js` and update the two "Mô hình"/"Nhóm provider là mục
tiêu" sections once the combo removal lands. `control` and `proxy_relay` are red on the current tree.
