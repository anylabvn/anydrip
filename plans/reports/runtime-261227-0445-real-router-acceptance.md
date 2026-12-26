# Runtime acceptance on real 9Router 0.6.5

Phase 5 evidence, 2026-12-26/27. The pinned release (`config/release.json` 0.6.5, integrity-checked
receipt) under `state/releases/0.6.5`, node v24.12.0, supervisor and ports owned by the test,
loopback fixtures only. Acceptance 1 and 2 of the plan, adapted to the shipped design: no combo —
one fleet provider whose AnyDrip bridge serves a five-member pool, model prefix `Fleet/`.

## Commands
- `PATH="/c/Strawberry/c/bin:$PATH" python tests/integration/fleet_runtime.py out/work-ctl/anydrip.exe`
- `PATH="/c/Strawberry/c/bin:$PATH" python tests/integration/fleet_runtime_replace.py out/work-ctl/anydrip.exe`
- Both read the exe from `out/work-ctl` (one arg), keep the release default, exit 0.

## fleet_runtime.py — PASS
- One user command (settings, trusted source, fleets/save count 5): five members ready, each with
  its own fixture proxy and own client/machine identity, no collisions.
- Real 9Router state: one connection, one node, connection active, no native proxy pool, node
  prefix `Fleet`, baseUrl `http://127.0.0.1:<admin>/bridge/<fleet>/v1`, `/api/combos` empty.
- Ten requests served round-robin by pool members; each origin POST carried exactly its member's
  identity and traversed only that member's proxy.
- Proxy killed: the dead member served nothing, the pool answered through another member.
- Stream: first token before the upstream finished; stream completed with DONE.
- Events, trace and monitor carry no key, prompt or identity value; trace spans input, router,
  output. Recovery during the tunnel: rebind-proxy, replaceAfterFailures 100.

## fleet_runtime_replace.py — PASS
Default policy (onRefusal replace, onFailure replace, rateLimitWaitSec 30):
- Upstream 429 on every identity: the refusal surfaced to the client as 503 (an upstream answer,
  not a transport drop); the rate-limited member kept its identity and proxy through several
  reconcile passes — no replacement while the window runs.
- Upstream 401: the refusal surfaced to the client; the refused member was replaced whole within a
  reconcile pass — successor with own identity and proxy, pool stayed at five, every other member
  untouched.
- One member's proxy killed: replaced whole with own identity and proxy; healthy members kept
  theirs; the 9Router connection kept its id and provider (the fleet's one provider).
- Reconcile 1 s, backoff 100 ms-2 s for CI budget.

## Fixed in the tests (not product)
- `assert_nine_router(lab, fleet_id)` call sites passed `members` before; the message now shows got/want.
- `fleet_runtime_replace.py` rewrote `refusal_stalls` to the durable evidence: the refusal reaches
  one member (identified from the origin POST), its reasonCode or, for auth, the replacement record
  (`refusals` is internal state, replacements are what status shows); wait for the successor, then
  the untouched-members check against the before snapshot; identity-status cleanup iterates the
  snapshot map.
- The replace scenario runs the default policy; reusing `start_fleet` (rebind-proxy HOLD) would
  never replace anything.

## Checked alongside
- `ctest --test-dir out/work-ctl`: 10/10 passed.
- `scripts/check_settings.py`: 123 keys. `scripts/check_architecture.py`: 7 boundaries.

## Not checked
- Five-member pool over public proxies (`real_chain.py --count 5`): the public pool yielded too few
  live proxies to admit five at once; retries when the pool is fuller.
- Refusal streaks beyond the first, refusalStreakBeforeStop (fleet stop with one-sentence reason),
  maxReplacementsPerHour ceilings on real 9Router.
- AnyDrip restart and the supervisor's own process controls during these scenarios.
