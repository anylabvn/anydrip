# Capability ledger

All rows are proposed deltas to verify against existing code. Preserve an already working implementation and add regression coverage. An open task is not proof that a feature is absent.

| Card | Change to verify | Acceptance by |
|---|---|---|
| [A101](jobs/dot-1.md) | Expose queue reason, admission limits, remaining budget and an honest unknown wait when prediction is unavailable. Reserve bounded bytes. | G101 |
| [A102](jobs/dot-1.md) | Review queue fairness within configured local limits. Bound waiting and prevent indefinite starvation under mixed work. | G101 |
| [A103](jobs/dot-1.md) | Define one terminal transition for queued, in-flight and disconnect cancellation. Release callbacks only for the matching generation. | G101 |
| [A104](jobs/dot-1.md) | Implement bounded drain with admission closed and visible remaining count. Mark unresolved effects interrupted without automatic resend. | G101 |
| [A105](jobs/dot-1.md) | Define mutually exclusive end states, an in-flight gauge and separate attempt counters with process start time. | G101 |
| [A201](jobs/dot-2.md) | Recognize complete events, pending fields, declared completion and explicit errors independently. Bound unfinished event data. | G102 |
| [A202](jobs/dot-2.md) | Validate the declared response shape and media type with separate invalid, empty, unsupported and upstream-error states. | G102 |
| [A203](jobs/dot-2.md) | Apply one explicit replay decision with method, opt-out, prior delivery, effect certainty, allowed attempts and remaining deadline. Stop on denial. | G102 |
| [A204](jobs/dot-2.md) | Declare bounded buffering and commit behavior for passthrough, initial, full and adaptive. Expose when a guarantee cannot be provided. | G102 |
| [A205](jobs/dot-2.md) | Expose typed local connect, first-byte, idle and overall timeout categories without copying request contents. | G102 |
| [A301](jobs/dot-3.md) | Present a per-request timeline from admission through terminal state with evidence age, wait reason, delivery boundary and cancellation result. | G103 |
| [A302](jobs/dot-3.md) | Expose sample window, process epoch and unavailable data. Plot queue and execution latency separately from first byte. | G103 |
| [A303](jobs/dot-3.md) | Show a schema-driven before and after, units, cross-field errors, pending restart and revert draft. Retain invalid edits locally. | G103 |
| [A304](jobs/dot-3.md) | Bind validated settings to a revision and atomically persist with recoverable error on contention. | G103 |
| [A305](jobs/dot-3.md) | Use an allowlist for local case summaries. Include versions, terminal categories and steps tried with preview and retention information. | G103 |
| [A401](jobs/dot-4.md) | Distinguish configured endpoint, port conflict and actual child readiness. Never terminate an unrelated process. | G699 |
| [A402](jobs/dot-4.md) | Bound restart attempts, expose failure reason and preserve explicit operator stop through delayed callbacks. | G699 |
| [A403](jobs/dot-4.md) | Model staged local artifacts, compatibility, readiness and previous selection. Promote only after a health check. | G699 |
| [A404](jobs/dot-4.md) | Replace stale package assumptions with explicit artifact and fixture paths. Exercise only isolated startup, readiness and shutdown. | G699 |
| [A405](jobs/dot-4.md) | Use a minimal offline container fixture to check writable state, local-only admin visibility, persistence and clean shutdown. Keep external services disabled. | G699 |
