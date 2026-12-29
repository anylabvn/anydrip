# Support playbook

These are scenarios to reproduce, not measured incident counts. Identify the failed step, check the named source, expose a reversible response, then verify the outcome below. When the evidence disagrees, keep the case unresolved and collect only the missing facts with consent.

## W01 · Admission and cancellation

**A101** · Expose queue reason, admission limits, remaining budget and an honest unknown wait when prediction is unavailable. Reserve bounded bytes.

Check [`components/gateway/src/input/admission.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/input/admission.cpp). Test empty queue, exact cap and one-over. Refusal leaves no reservation. A cancelled request frees its bytes.

**A102** · Review queue fairness within configured local limits. Bound waiting and prevent indefinite starvation under mixed work.

Check [`components/gateway/src/input/scheduler.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/input/scheduler.cpp). Replay a fixed burst with slow and fast jobs. Each eligible job executes or receives an explicit deadline outcome.

**A103** · Define one terminal transition for queued, in-flight and disconnect cancellation. Release callbacks only for the matching generation.

Check [`components/gateway/src/input/scheduler.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/input/scheduler.cpp) · [`components/gateway/src/input/attempt.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/input/attempt.cpp). Race timeout, completion and two cancellations at the same tick. One terminal event and one release.

**A104** · Implement bounded drain with admission closed and visible remaining count. Mark unresolved effects interrupted without automatic resend.

Check [`components/gateway/src/gateway.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/gateway.cpp) · [`apps/supervisor/manager.mjs`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/supervisor/manager.mjs). Restart during a synthetic long request. No new admission during drain and no fabricated success on restart.

**A105** · Define mutually exclusive end states, an in-flight gauge and separate attempt counters with process start time.

Check [`components/core/src/metrics.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/core/src/metrics.cpp). Verify admitted equals terminal plus outstanding across a deterministic run. A restart shows a new epoch.

## W02 · Delivery and retry correctness

**A201** · Recognize complete events, pending fields, declared completion and explicit errors independently. Bound unfinished event data.

Check [`components/gateway/src/inspect/sse_events.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/inspect/sse_events.cpp). Split UTF-8 and CRLF at every boundary. A missing required terminator is incomplete. A comment is never content.

**A202** · Validate the declared response shape and media type with separate invalid, empty, unsupported and upstream-error states.

Check [`components/gateway/src/inspect/json_check.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/inspect/json_check.cpp) · [`components/gateway/src/inspect/classify.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/inspect/classify.cpp). Test empty 204, malformed 200, structured denial and legitimate empty content. Preserve meaningful status without raw bodies.

**A203** · Apply one explicit replay decision with method, opt-out, prior delivery, effect certainty, allowed attempts and remaining deadline. Stop on denial.

Check [`components/gateway/src/input/completion.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/input/completion.cpp). Simulate an accepted POST with lost acknowledgment and a stream cut after one byte. Both yield one upstream effect. Honor rate-limit wait.

**A204** · Declare bounded buffering and commit behavior for passthrough, initial, full and adaptive. Expose when a guarantee cannot be provided.

Check [`components/gateway/src/exchange.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/exchange.cpp) · [`components/gateway/src/input/config.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/input/config.cpp). Cross the configured byte bound with a slow consumer. Never silently change a full-response promise or merge two attempts.

**A205** · Expose typed local connect, first-byte, idle and overall timeout categories without copying request contents.

Check [`components/network/src/errors.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/network/src/errors.cpp) · [`components/network/src/telemetry.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/network/src/telemetry.cpp). Inject each timeout separately in loopback. A local deadline cannot be exceeded by a nested wait.

## W03 · Operator console and diagnosis

**A301** · Present a per-request timeline from admission through terminal state with evidence age, wait reason, delivery boundary and cancellation result.

Check [`apps/console/pages/requests.js`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/console/pages/requests.js) · [`apps/console/pages/trace.js`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/console/pages/trace.js). A user can distinguish local queue, upstream wait and partial delivery by one reference. Missing stages stay unknown.

**A302** · Expose sample window, process epoch and unavailable data. Plot queue and execution latency separately from first byte.

Check [`apps/console/pages/charts.js`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/console/pages/charts.js) · [`docs/architecture.md`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/docs/architecture.md). A process restart breaks the series. An empty period does not display zero latency.

**A303** · Show a schema-driven before and after, units, cross-field errors, pending restart and revert draft. Retain invalid edits locally.

Check [`apps/console/config/validate.js`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/console/config/validate.js) · [`config/settings.schema.json`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/config/settings.schema.json). Supply inconsistent deadlines and a stale revision. No partial save or lost edits. Redact sensitive values.

**A304** · Bind validated settings to a revision and atomically persist with recoverable error on contention.

Check [`components/control/src/ops/settings.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/control/src/ops/settings.cpp) · [`components/storage/src/settings_store.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/storage/src/settings_store.cpp). Two edits from the same revision result in one save and one explicit conflict. Locked database leaves prior values intact.

**A305** · Use an allowlist for local case summaries. Include versions, terminal categories and steps tried with preview and retention information.

Check [`components/integrations/src/redaction.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/integrations/src/redaction.cpp) · [`components/control/src/ops/observe.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/control/src/ops/observe.cpp). Synthetic secret markers in nested headers, URLs and error strings never appear in the support file.

## W04 · Startup and recovery

**A401** · Distinguish configured endpoint, port conflict and actual child readiness. Never terminate an unrelated process.

Check [`apps/supervisor/network.mjs`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/supervisor/network.mjs). Bind a fixture port in advance. Show a conflict, leave the owner untouched and close only owned handles.

**A402** · Bound restart attempts, expose failure reason and preserve explicit operator stop through delayed callbacks.

Check [`apps/supervisor/manager.mjs`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/supervisor/manager.mjs) · [`apps/supervisor/child-process.mjs`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/supervisor/child-process.mjs). Crash a synthetic child repeatedly. A requested stop cancels pending starts and orphaned watchers.

**A403** · Model staged local artifacts, compatibility, readiness and previous selection. Promote only after a health check.

Check [`apps/supervisor/releases-state.mjs`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/supervisor/releases-state.mjs). Interrupt a local staged update. Reopen the previous artifact and configuration without fetching a new release.

**A404** · Replace stale package assumptions with explicit artifact and fixture paths. Exercise only isolated startup, readiness and shutdown.

Check [`tests/integration/managed.py`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/tests/integration/managed.py) · [`docs/architecture.md`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/docs/architecture.md). Run from a path with spaces and missing optional assets. Missing required files produce a concrete startup diagnosis.

**A405** · Use a minimal offline container fixture to check writable state, local-only admin visibility, persistence and clean shutdown. Keep external services disabled.

Check [`docker/README.md`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/docker/README.md) · [`docker/docker-compose.yml`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/docker/docker-compose.yml). Reopen an isolated volume, then try a read-only copy. Report the permission problem without modifying the original.
