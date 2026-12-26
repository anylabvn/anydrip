# AnyDrip rewrite: goal-driven config & monitor

Status: in progress (docs pass 2026-12-25 18:30). Contract for all agents: [contract.md](contract.md)
Backup of the previous tree: `out/pre-rewrite/source-261225.tar.gz` (HEAD does not contain it).
Per-agent state and what each one verified: `plans/reports/`.

## Outcome
User declares operating parameters and goals. The app finds, checks and binds proxies, registers one provider
per fleet in 9Router pointed back at the output relay, and serves every request through a member (proxy +
identity) it picks and holds, then keeps it that way. No manual step chain, no combo.

## Constraints
- Existing code may be replaced freely. Keep: C++20 + vanilla JS console, SQLite, unmodified 9Router via API.
- No tunable literal in code. One schema owns key, default, bounds, unit, label, description.
- Upstream 401/403/429 is the provider's own answer: `fleet.onRefusal` decides between replacing the member
  (`replace`, default in this contract) and keeping it and waiting (`wait`).
- Identity = application headers per provider. No impersonation of real client products.
- Tests use loopback fixtures and temporary state only.

## Phases
| # | Work | Owner | Depends | State in the code |
|---|---|---|---|---|
| 1 | Settings schema, typed access, migration, storage | core | - | built; schema check passes (119 keys) |
| 2 | Relay in/out, transport, trace | data-plane | 1 (header first) | built; `integration` and `proxy_relay` are registered in ctest |
| 3 | Proxy supply automation, fleet reconciler, 9Router adapter | control-plane | 1 (header first) | built; combo removal and the refusal policy are still being changed |
| 4 | Console rewrite | console | contract | built; 14 pages fed by the schema |
| 5 | Test migration, 5/5/5 end to end | tests | 1-3 | unit and loopback integration in ctest; no report of a run on real 9Router 0.6.5 |
| 6 | Review, visual QA, docs | reviewers | 1-5 | review filed, findings open; README and `docs/architecture.md` rewritten |

"Built" above means the code exists and compiles; it is not release proof. Acceptance below is unverified
unless a report in `plans/reports/` says otherwise.

## Acceptance
Run on real 9Router 0.6.5 (phase 5 evidence: [runtime-261227-0445-real-router-acceptance.md](../reports/runtime-261227-0445-real-router-acceptance.md)):
acceptance 1 and 2 pass in the shipped form — no combo; one fleet provider whose bridge serves a
five-member pool.
1. Creating one fleet {count 5, name X} with 5 usable proxies yields 1 provider registered in real 9Router
   0.6.5, pointed at the output relay; the relay holds 5 members with 5 distinct proxies and 5 distinct
   identities and serves every request through one of them, with one user command and no combo.
2. Killing a bound proxy retires that member and puts a new one (own identity, own proxy) into the pool without
   user action, and a request in flight is rerouted to another member instead of failing; a stopped goal
   explains why in one sentence.
3. A transient proxy failure never reaches the client: the relay cuts the bad route early, retries inside the
   same request, and the client sees one clean answer. A 401/403/429 from the provider follows
   `fleet.onRefusal` and is never reported as a relay fault.
4. Every tunable is in the schema, reachable in the console, and takes effect. Checked by a script.
5. Console separates client side, 9Router, and provider side; trace shows one request across all hops.
6. At 1366x768 the monitor page shows its main tables without page scroll.
7. Build, unit, integration and architecture checks pass.
