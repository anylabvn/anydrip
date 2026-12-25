# AnyDrip rewrite: goal-driven config & monitor

Status: in progress. Contract for all agents: [contract.md](contract.md)
Backup of the previous tree: `out/pre-rewrite/source-261225.tar.gz` (HEAD does not contain it).

## Outcome
User declares operating parameters and goals. The app finds, checks, admits and binds proxies, creates
providers, registers them in 9Router and builds the combo, then keeps it that way. No manual step chain.

## Constraints
- Existing code may be replaced freely. Keep: C++20 + vanilla JS console, SQLite, unmodified 9Router via API.
- No tunable literal in code. One schema owns key, default, bounds, unit, label, description.
- Upstream 401/403 stops the provider, 429 waits. Neither ever triggers replacement, a new identity or proxy.
- Identity = application headers per provider. No impersonation of real client products.
- Tests use loopback fixtures and temporary state only.

## Phases
| # | Work | Owner | Depends |
|---|---|---|---|
| 1 | Settings schema, typed access, migration, storage | core | - |
| 2 | Relay in/out, transport, trace | data-plane | 1 (header first) |
| 3 | Proxy supply automation, fleet reconciler, 9Router adapter | control-plane | 1 (header first) |
| 4 | Console rewrite | console | contract |
| 5 | Test migration, 5/5/5 end to end | tests | 1-3 |
| 6 | Review, visual QA, docs | reviewers | 1-5 |

## Acceptance
1. Creating one fleet {count 5, combo X} with 5 usable proxies yields 5 providers, 5 distinct proxies,
   5 distinct identities, one 5-member combo in real 9Router 0.6.5, with one user command.
2. Killing a bound proxy retires that provider and puts a new one (own identity, own proxy) in the same
   combo position without user action; a stopped goal explains why in one sentence.
3. Every tunable is in the schema, reachable in the console, and takes effect. Checked by a script.
4. Console separates client side, 9Router, and provider side; trace shows one request across all hops.
5. At 1366x768 the monitor page shows its main tables without page scroll.
6. Build, unit, integration and architecture checks pass.
