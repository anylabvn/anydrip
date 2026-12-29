# AnyDrip · W01 · Admission and cancellation

Use a fake clock and a fixed local endpoint. Admit a burst, cancel queued and running jobs, drain and prove counts, bytes and ownership reconcile to zero.

## A101 · Expose queue reason, admission limits, remaining budget and an honest unknown wait when prediction is unavailable

WAVE: W01
SAU: G100
SUA: components/gateway/src/input/admission.cpp components/gateway/src/input/config.cpp tests/refactor/A101/**
HD: C1 C2 C3 C4 T1

Read [`components/gateway/src/input/admission.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/input/admission.cpp).

Expose queue reason, admission limits, remaining budget and an honest unknown wait when prediction is unavailable. Reserve bounded bytes.

**Acceptance** · Test empty queue, exact cap and one-over. Refusal leaves no reservation. A cancelled request frees its bytes.

Use the existing entry point where owned. When shared wiring belongs to G101, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A102 · Review queue fairness within configured local limits

WAVE: W01
SAU: G100
SUA: components/gateway/src/input/scheduler.cpp tests/refactor/A102/**
HD: C1 C2 C3 C4 T1

Read [`components/gateway/src/input/scheduler.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/input/scheduler.cpp).

Review queue fairness within configured local limits. Bound waiting and prevent indefinite starvation under mixed work.

**Acceptance** · Replay a fixed burst with slow and fast jobs. Each eligible job executes or receives an explicit deadline outcome.

Use the existing entry point where owned. When shared wiring belongs to G101, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A103 · Define one terminal transition for queued, in-flight and disconnect cancellation

WAVE: W01
SAU: G100
SUA: components/gateway/src/input/cancel/** tests/refactor/A103/**
HD: C1 C2 C3 C4 T1

Read [`components/gateway/src/input/scheduler.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/input/scheduler.cpp) · [`components/gateway/src/input/attempt.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/input/attempt.cpp).

Define one terminal transition for queued, in-flight and disconnect cancellation. Release callbacks only for the matching generation.

**Acceptance** · Race timeout, completion and two cancellations at the same tick. One terminal event and one release.

Use the existing entry point where owned. When shared wiring belongs to G101, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A104 · Implement bounded drain with admission closed and visible remaining count

WAVE: W01
SAU: G100
SUA: components/gateway/src/lifecycle/** tests/refactor/A104/**
HD: C1 C2 C3 C4 T1

Read [`components/gateway/src/gateway.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/gateway.cpp) · [`apps/supervisor/manager.mjs`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/supervisor/manager.mjs).

Implement bounded drain with admission closed and visible remaining count. Mark unresolved effects interrupted without automatic resend.

**Acceptance** · Restart during a synthetic long request. No new admission during drain and no fabricated success on restart.

Use the existing entry point where owned. When shared wiring belongs to G101, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A105 · Define mutually exclusive end states, an in-flight gauge and separate attempt counters with process start time

WAVE: W01
SAU: G100
SUA: components/core/src/metrics.cpp components/core/include/anydrip/core/metrics.hpp tests/refactor/A105/**
HD: C1 C2 C3 C4 T1

Read [`components/core/src/metrics.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/core/src/metrics.cpp).

Define mutually exclusive end states, an in-flight gauge and separate attempt counters with process start time.

**Acceptance** · Verify admitted equals terminal plus outstanding across a deterministic run. A restart shows a new epoch.

Use the existing entry point where owned. When shared wiring belongs to G101, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## G101 · Integrate admission and cancellation

WAVE: W01
SAU: A101 A102 A103 A104 A105
SUA: CMakeLists.txt components/gateway/CMakeLists.txt components/control/CMakeLists.txt components/core/CMakeLists.txt components/network/CMakeLists.txt components/storage/CMakeLists.txt apps/gateway/main.cpp apps/console/app.js config/settings.schema.json docs/architecture.md README.md components/gateway/src/input/relay.hpp docs/refactor/evidence/W01/** tests/refactor/integration/W01/**
HD: C1 C2 C3 C4 T2

Use a fake clock and a fixed local endpoint. Admit a burst, cancel queued and running jobs, drain and prove counts, bytes and ownership reconcile to zero.

Check every acceptance case above. Write the measured baseline or integration ledger in the assigned evidence directory. Compare the last accepted revision and this exact build with the same inputs. Use 05-build-test.md and 14-coverage.md. Preserve unsupported labels. Keep reports with the final commit outside the tree to avoid a self-referencing hash.
