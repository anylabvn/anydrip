# Control plane: fleet, reconciler, proxy supply

Status: DONE_WITH_CONCERNS

## Done
- Fleet model, storage, pure planner (`components/control/src/fleet/planner.cpp`) and executor (`remote.cpp`).
- Member lifecycle (contract section 3): replace / rebind-proxy / stop, hourly limit, successor takes the
  combo position. 401/403/429 never replace or rebind.
- Demand-driven proxy supply with admission policy and explicit proxy states.
- Admin API as a handler table (`src/ops/`), bridge, monitor merge, profile migration.
- Old pool, provision and provider-profile sources removed and split by responsibility.

## Lifecycle decisions and team feedback
- Every member, initial or successor, is called once through its own path before it counts as ready:
  `GET /bridge/<id>/v1/models` over loopback (`src/probe.cpp`). No quota is spent. Below 500 proves it; 5xx
  keeps the member and retries; 401/403/429 freeze it; no answer or a proxy failure drops a successor and
  tries another proxy with backoff.
- Dropped successors do not count as replacements. Their own bound is 3 x `fleet.maxReplacementsPerHour`
  per hour (named constant, not a setting).
- Errors with no peer proving the service works: the proxy is rechecked first. Proxy fails: replace. Proxy
  passes, or there is no check address: keep the member and say why.
- Changed `system.*` / `router.apiTimeoutMs` settings go to the supervisor (`{action:"save",body}`); its
  errors are returned. Tested with a stand-in manager.
- Exceptions in pool jobs answer the caller instead of terminating (`control/guarded.hpp`, unit tested).
- Console fields: member `action`, `input.baseUrl`, `router.url`, `supply.usableByProtocol`, source
  `nextFetchAt`; replacement entries keep `oldId` and `newId`.

## Verification
- Build in `out/work-control` (Release): clean.
- `ctest` 9/9 passed three runs in a row, with `OPENSSL_CONF` pointing at Git's `openssl.cnf`. Without it
  `proxy_relay` fails, because Strawberry `openssl` looks for a config path that does not exist here.
- `check_settings.py` 117 keys; `check_architecture.py` 7 boundaries.
- `gateway.py` input pacing assertion failed once earlier, then passed on every later run.

## Bugs found by tests
- `for (... : temporaryJson.items())` crashed the gateway on any restart with stored data.
- One pass could exceed the hourly replacement limit and give two successors the same proxy.
- A rebound or re-targeted member could wait up to `fleet.providerPauseSec` before being probed again.

## Not verified
- Real 9Router 0.6.5 (fake only), real providers, real proxies, `anthropic-compatible` end to end.
- Replacement and restart under load.

## Behaviour to know
- A refused (401/403/429) member is not replaced until the refusal ends, so no successor inherits a wait.
- A successor that answers only 5xx stays in preparation; the old member stays out of service meanwhile.
- 9Router proxy-pool slots (`anydrip/N`) are no longer synced; migration reports them in `problems`.
- Member p95 latency is in memory only.
- Extra ops beyond the contract: `queue`, `runtime`.

## For other owners
- `tests/integration/provider_runtime.py` is being ported by `acceptance`.
- Test files split: `tests/unit/control_world.hpp`, `control_lifecycle.hpp`,
  `tests/integration/provider_fixtures.py`, `router_fixture.py`.
