# Phase 1: settings, storage, wiring

Status: DONE_WITH_CONCERNS

## Built
- `config/settings.schema.json`: 117 keys with areas, groups, cross-field rules, Vietnamese labels, legacy names.
- `components/core`: `settings.hpp`, `setting_checks.cpp`, `options.hpp`. `processUsage()` returns `ramMiB`.
- `components/storage`: prepared statements, schema version 1, indexed events with cursor and retention, `settings_store`.
- `apps/gateway` wiring, `apps/supervisor` split into modules, `scripts/check_settings.py`, unit tests.
- Removed `config.cpp`, `gateway.json`, `defaults.json`, `defaults.hpp.in`.

## Changes after review
- Added `fleet.onFailure`, `fleet.replaceAfterFailures`, `fleet.maxReplacementsPerHour`.
- Removed `fleet.rotateProxy` (legacy false -> `stop`, true -> `replace`) and `fleet.providerFailures` (same meaning as `replaceAfterFailures`). `proxyFailures` judges the proxy; `providerPauseSec` is the rest of a broken member that cannot be replaced yet. control-plane code reads the new keys; no reply to the message itself.
- Wording: "provider", "nhóm provider", "dịch vụ AI"; rewrote descriptions that only repeated the label.
- Legacy values equal to an old default no longer override the new default (`healthSec`, `fetchSec`, `checkWorkers`, `reserve`).
- `scripts/package.py` takes an optional output directory.

## Verified
- ctest (out/work-core): 6/9 pass; settings check 117 keys; architecture check passes.
- `package.py` run into a temporary directory; the packaged `AnyDrip.exe --headless` with temporary state served the console (HTTP 200) and answered runtime status; no listeners left.
- Migration on a copy of `state/` database: version 0 -> 1, integrity ok, old `config` row and events kept, original files unchanged (sha256). The real database holds only `config` and one event, so proxy/source/preset migration is covered by unit tests only. This run was made before the old-default rule; that rule is covered by unit tests.

## Failing
- `integration`, `providers`, `proxy_relay`: Python tests use the old API and deleted files. Phase 5.

## Open, other owners
1. control-plane, serious: range-for over `.items()` of a temporary (undefined behaviour) at `control/src/fleet/reconciler.cpp:41,47`, `control/src/ops/settings.cpp:50`, `proxy/src/supply.cpp:23,25`. The build warns.
2. control-plane: `system.*` / `router.apiTimeoutMs` patches are not forwarded to the supervisor manager.
3. control-plane: exceptions in `c.views` jobs terminate the process.
4. data-plane: `network/include/anydrip/network/transport.hpp:2` still includes `core/config.hpp`, so the one-line shim `components/core/include/anydrip/core/config.hpp` is not removed (item 5 of the review).
5. docs: `README.md:22` names deleted files.

## Not verified
- Real 9Router flows (connect, update, rollback, drain).
- Whether every key takes effect; the check only proves each is named in code.

## Follow-up: migration on realistic data

Supersedes the test counts and the control-plane items 1 above.

- ctest (out/work-core): 9/9 pass. The `.items()` lifetime problem is fixed.
- The running old app (`--state out/component-build/state-check`) holds only `config`, `proxyRelayCredential`, `relaySlots` and one event: no proxies or sources. Read through a read-only SQLite backup; process left running.
- Realistic run used a backup of `out/anydrip-provider-c30g1y46.sqlite` (old-app output with 2 provider profiles) plus 5000 synthetic proxies, 3 sources and 1 preset in the old format. Two starts.
  - 5002 proxies before and after; 200 blocked and 502 allowed match in the API.
  - 3 sources kept with their enabled flag. Old sources carry no trust mark, so they migrate as untrusted.
  - 2 profiles became one fleet of 2 with the same ids, client ids, machine ids and 9Router connections. `config`, `providerProfiles` and `providerHealth` rows unchanged.
  - 9Router was unreachable in this test, so adoption inside a real 9Router is not verified. No control-plane defect found.
- Migration now logs one `settings_migrated` event listing key, old, new (and preset name) for each value that differs after conversion.

### Defaults that differ between old and new

| Key (old name) | Old | New | Reason |
|---|---|---|---|
| `proxy.reserve` (`reserve`) | 15 | 3 | Was spare on top of a fixed target; demand now comes from the fleets, so a smaller spare is enough |
| `proxy.checkConcurrency` (`checkWorkers`) | 4 | 8 | Supply runs unattended and should fill a shortage faster |
| `proxy.recheckSec` (`healthSec`) | 0 | 300 | Results expire after 600 s; with no recheck, bound proxies would go stale |
| `proxy.sourceRefreshSec` (`fetchSec`) | 0 | 900 | No manual fetch step any more |

A stored value equal to the old default takes the new one; the event records it. A user who chose the old value on purpose must set it again.
Removed without replacement: `target`, `autoTune`, `lowReserve`, `scanSec`, `syncSec`.

### Still open
- `transport.hpp:2` (data-plane) still includes `core/config.hpp`; shim not deleted.
- The `dist/` directory is blocked by a local hook, so it was not searched for old state.
