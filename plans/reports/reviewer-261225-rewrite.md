# Review of the AnyDrip rewrite

Files as of 2026-12-25 15:12. Read-only review, own build in `out/work-review`.

- **Reproduced**: I ran it. End to end means the real `anydrip.exe` with a loopback fake 9Router (`out/work-review/e2e.py`); unit means the component libraries (`out/work-review/exp.cpp`).
- **Read**: traced in the code only.

`control_unit` passed on my build. I did not run the rest of ctest.

## Critical

### C1. Deeply nested JSON kills the gateway (data-plane, reproduced end to end)
`components/gateway/src/inspect/classify.cpp:11`

- Failure: a 200 response `{"error":[[[...]]]}` nested 12,000 levels (24 KB) overflows the stack in the recursive `dump(j)`. Exit code 0xC00000FD, all connections lost. 8,000 levels survived. No try/catch can stop it.
- Also reached from `inspect/json_check.cpp:54` and `inspect/sse_events.cpp:31` (SSE path read, not run).
- Fix: a depth limit in the one place that parses JSON from the network; treat deeper bodies as `invalid_json`.

## High

### H1. A locked database stops the process (control-plane, reproduced end to end)
`components/control/src/admin.cpp:97`

- Failure: the relay `span` hook writes to SQLite on the IO thread with no catch. With a write lock held on `gateway.sqlite`, one CONNECT with bad credentials stalled IO and the process exited with code 1, "State busy or full". A full disk should do the same (read).
- Fix: post the write to the control thread.

### H2. A 429 can lead to a new identity (control-plane, reproduced, unit)
`components/control/src/fleet/health.cpp:24-30`

- Failure: `cool()` replaces cause `rate_limit` with `provider_errors` when late 5xx results arrive during the wait. `frozen()` becomes false and `replaceMembers` creates a successor. Run: 429 with a 600 s wait, five 502s, one healthy peer: members 2 -> 3.
- `consecutive` is not reset by the 429, so four earlier errors plus one late one are enough.
- Fix: keep the cause until the 429 wait has passed.

### H3. The reconciler can stop until restart (control-plane, partly reproduced)
`components/control/src/fleet/remote.cpp:23-120`

- Failure: `busy` is not reset if `planned()` throws, and `ControlContext::post` swallows the exception, so `pulse()` never observes again. A database write error would do this (read).
- Reproduced for the planner only: a numeric `isActive` makes it throw (`components/integrations/src/resources.cpp:34`). Whether 9Router ever sends one is unknown.
- Fix: catch in the posted job, reset `busy`, back off, log.

### H4. A shared outage replaces healthy members (control-plane, partly reproduced)
`components/control/src/fleet/replacement.cpp:59-61`

- Failure: the "proxy" verdict has no guard for all members breaking together, which the contract asks for. With 3 of 3 proxies quarantined and 3 spares, 3 successors were created in one pass (unit).
- Causes, read only: `proxy.checkUrl` is down, or the AI host is unreachable, because `connect_failed` counts against the proxy (`bridge.cpp:260`).
- The proof step delays the swap until the AI service answers; it does not prevent it.
- Fix: when all active members break in the same window, wait and recheck.

### H5. Data race on settings (control-plane, read)
`components/control/src/bridge.cpp:237`, `components/control/src/admin.cpp:69`

- Failure: the IO thread reads a plain `shared_ptr` that the control thread reassigns when settings are saved. Possible use-after-free.
- Fix: an IO-owned copy, or set the expiry from a control job.

### H6. One combo blocks all combos (data-plane, reproduced end to end)
`components/gateway/src/input/admission.cpp:28`, `input/completion.cpp:53`, `input/scheduler.cpp:99`

- Failure: names without "/" all use the circuit `provider:unknown`. After combo-a got a 429, combo-b was answered 429 and never reached 9Router.
- Fix: key the circuit by model when there is no provider.

### H7. Numeric Retry-After has no limit (data-plane, reproduced, unit and end to end)
`components/gateway/src/inspect/classify.cpp:46`

- Failure: `999999999` is taken as about 31 years; `longestSec` applies only when the number does not fit an int. The value also reaches the stored `until` of a member (read).
- Fix: clamp to `longestSec`.

## Medium

| # | Where | Failure | Fix |
|---|---|---|---|
| M1 | `components/network/src/tunnel/session.cpp:98-106`, `race.cpp:56-57` (read) | At `setup_timeout`, a dial that only just started is reported as `connect_timeout` and counts against the proxy | Count only dials that had the full `connectMs` |
| M2 | `components/integrations/src/resources.cpp:73-84` (duplicate case reproduced, unit) | A duplicate or wrong-kind node is deleted even if a user's own connection uses it | Same foreign check as `planRemoval` |
| M3 | `components/control/src/migrate.cpp:120-171` (read) | Fleets are saved one by one and the marker last; a crash between them creates duplicate fleets on the next start | One transaction |
| M4 | `components/control/src/fleet/remote.cpp:181` (read) | A 429 from 9Router's management API counts as a write error and can lead to replacement | Exclude 429 like 401/403 |
| M5 | `components/control/src/fleet/state.cpp:102-104` (reproduced, unit) | Count 5 -> 4 -> 5 before removal finishes gives index 6; with an indexed key variable that key is missing | Free the index of retiring members |
| M6 | `components/control/src/bridge.cpp:97` (read) | The control thread may hold the last reference to a client and destroy its socket off the IO thread | Release the reference on the IO thread |
| M7 | `components/gateway/src/input/admission.cpp:77` (read) | Bodies are buffered before `input.memoryMiB` is checked: 192 x 16 MiB, about 3 GiB | Reserve while reading |
| M8 | `components/proxy/src/sources.cpp:31-47` (read, cost not measured) | With a full inventory every new URL scans all of it on the control thread, which also resolves CONNECT leases | Pick victims once per import |
| M9 | `components/gateway/src/gateway.cpp:110` (read) | On shutdown the output relay refuses calls while the input relay still sends queued ones | Stop output after input is idle |
| M10 | `apps/supervisor/runtime.mjs:167-175` (read) | The restart count is shared by both children and never reset, so auto-restart ends after 4 in total | Count per child, reset after stable running |

## Low (read)

- `components/gateway/src/hop_metrics.cpp`: samples are trimmed only when stats are read.
- `components/proxy/src/query.cpp:88`, `sources.cpp`: raw BEGIN/COMMIT without the database lock; other threads' writes join and can be rolled back.
- `apps/supervisor/releases.mjs`: old releases and staging folders are never removed.
- `components/control/src/ops`: router status answers HTTP 400 when 9Router is down.
- `components/control/src/fleet`: a member suspended with no spare proxy loses its combo position.
- `curl_loop.cpp`, `dialer.cpp`: duplicated socket helpers.

## 401/403/429

No path found from 401 or 403 to replacement, a new identity or another proxy. 429 has two: H2 and M4.

## Not covered

- `tests/unit` (only partly read), `scripts/` except `package.py` and `start.cmd`, `apps/launcher`.
- Real 9Router behaviour, load, soak, race detector.
- Idle close handling in `components/network/src/tunnel`: skipped as instructed, data-plane is changing it.
