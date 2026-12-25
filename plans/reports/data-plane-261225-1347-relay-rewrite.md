# Phase 2: input relay and output relay

Status: DONE_WITH_CONCERNS

## Changed
- `components/network`: rewritten. HTTP client/server, `CurlLoop`, telemetry, trace, transport, and `tunnel/`
  split into session, race, dialer, warm pool, route book, socket pump, metrics, stats. Old `http.cpp` and
  `proxy_relay*` removed.
- `components/gateway`: rewritten. Facade, `input/`, `output/`, `inspect/`, series sampler, hop metrics,
  exchange. Old `request.cpp`, `guard.cpp` removed.
- Settings are read once per configure into typed structs. The 4/15 ms tick is replaced by event-driven
  wakeups; `system.relayTickMs` still paces the warm-pool controller.
- Telemetry follows contract section 4; spans follow section 5.
- Tests ported: `tests/unit/gateway.cpp`, `tests/integration/gateway.py`, `tests/integration/proxy_relay.py`.
  Added live reconfiguration, trace spans, series, correlation inference.
- Deleted `tests/integration/localhost.key` and `localhost.pem`. The relay test creates a certificate in a
  temp directory (needs `openssl`; Git for Windows provides it).

## Commands and results
Build directory `out/work-data`, Release. curl DLL directory from `out/deps` on `PATH`.

| Command | Result |
|---|---|
| `cmake --build out/work-data` | no errors |
| `out/work-data/gateway_unit.exe` | `unit passed` |
| `python tests/integration/gateway.py <exe>` | all five blocks passed, including restart |
| `python tests/integration/proxy_relay.py <exe>` | four scenarios passed, two consecutive runs |
| `python scripts/check_architecture.py` | 7 component boundaries passed (run before the last control-plane edits) |

## Bugs found by the tests
- Incoming `X-AnyDrip-Trace` was looked up with mixed case and never matched. Fixed in `gateway.cpp`.
- Range-for over `.items()` of a temporary in supply and fleet loaders broke restart. Reported to
  control-plane; restart now passes.

## Assertions that changed, and why
- 9Router proxy pools (`sync`, native wrapper, rollback, foreign pool preserved) no longer exist. Relay tests
  authenticate with the member lease instead. The `template` op is also gone.
- `manual` proxy mode is gone. "Never rotates" and "revoked fails closed, no direct" run on a sticky member.
- Exclusive/sticky members have one route, so racing and half-open cases use round-robin where two routes are
  needed.
- Relay fixture bounds raised from 50/150 ms to 500/1000 ms: the Python proxy exceeded 50 ms in some runs and
  failed unrelated cases. Cases that measure timeouts still set their own bounds.
- After the early-closed warm tunnel case the test now waits out `output.proxyPauseMs` (see below).
- Old log `stage` filter is now the events `area` filter.

## Concerns
1. A proxy that closes an idle standby tunnel before its TTL counts as a route failure (`warm_closed`,
   behaviour kept from the old code). A sticky/exclusive member has only that route, so its requests fail
   with `proxy_unavailable` for `output.proxyPauseMs` (default 15 s, growing on repeats). Recommendation:
   retire the tunnel without pausing the route. Needs a decision; not changed.
2. Other agents were still editing while the last runs happened. Rerun the three test commands on the final
   tree.
3. `tests/unit/gateway.cpp` (480 lines) and `proxy_relay.py` (about 700) exceed the 300-line target.
   Product files are all about 200 lines or fewer.
4. `proxy_relay.py` imports fixtures from `tests/integration/provider_fixtures.py`, owned by another agent.

## Not verified
- Real 9Router, real proxies, public networking, soak or load behaviour.
- IPv6 routes and a non-Windows build.
- `tests/integration/providers.py`, `provider_runtime.py`, `managed.py` (not mine, not run).
