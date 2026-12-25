# Handoff, 2026-12-25 about 15:15

Work paused by the usage limit. Nothing committed. Backup of the old tree: `out/pre-rewrite/source-261225.tar.gz`.
Read `contract.md`, this file, then `plans/reports/`. Check code on disk, not only the reports.

## Contract addition (not yet in contract.md, section 3)
List entries with loopback, private or reserved addresses are dropped. Exception: a source with `trusted:true` whose
own URL host is a literal loopback IP may supply loopback proxies. Host names never qualify, redirects are not
followed, private ranges stay excluded. Adding by hand is unchanged.

## State
- core: settings, storage, supervisor done. ctest 9/9 at 14:50, before later changes. `core/config.hpp` shim remains.
- control-plane: fleets, supply, replacement, verify before swap done. Review fixes assigned, not confirmed.
- data-plane: relays rewritten. Nothing changed on disk under `components/network` since 14:31, although it told
  core an edit was made. Cause unknown.
- console: done against fixture data, visual fixes assigned.
- acceptance: no 5/5/5 result. It needs the loopback rule above.
- reviewer: `plans/reports/reviewer-261225-rewrite.md`, 1 critical, 7 high. None confirmed fixed.

## Open, in order
1. control-plane: late errors overwrite the 429/auth state and allow a replacement (`fleet/health.cpp`).
2. data-plane: nested JSON overflows the stack (`inspect/classify.cpp`); bounded parse everywhere.
3. control-plane: SQLite write on the IO thread, stuck `busy`, settings race in `bridge.cpp`, loopback source rule.
4. control-plane: all proxies failing together: request `proxy.checkUrl` directly first; unreachable means
   inconclusive, no replacement. This replaces an earlier instruction of mine.
5. data-plane: circuit shared by all combos, `Retry-After` clamp, idle close must not pause a route, dials that just
   started must not count as proxy failures, self-contained openssl config, request path (no query), startedAt, sizes,
   flaky pacing test in `gateway.py`.
6. control-plane: read `fleet.maxProbeAttemptsPerHour`; member `reasonCode`, `nextAttemptAt`, `action`; the
   reviewer's medium and low findings.
7. console: config density, readable times, zero meanings, cut-off reasons, fixture successor needs its own proxy and
   identity, process controls on the real supervisor.
8. acceptance on real 9Router 0.6.5; does its model listing pass through the bridge and the provider's proxy?
9. reviewer reruns its reproductions. Freeze the tree, full ctest, 30 minute soak with the reviewer's triggers.
10. README and `docs/architecture.md` still describe the old app. Remove empty `components/lab`, `summary.tmp.json`.

The old `anydrip.exe` on 20129/20130 belongs to the user.
