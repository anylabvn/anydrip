# AnyDrip · W03 · Operator console and diagnosis

Use the local console to explain a failed request, preview a configuration change, recover a rejected save and export a minimal incident report.

## A301 · Present a per-request timeline from admission through terminal state with evidence age, wait reason, delivery boundary and cancellation result

WAVE: W03
SAU: G102
SUA: apps/console/pages/requests.js apps/console/pages/trace.js apps/console/lib/requests.js tests/refactor/A301/**
HD: C1 C2 C3 C4 T1

Read [`apps/console/pages/requests.js`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/console/pages/requests.js) · [`apps/console/pages/trace.js`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/console/pages/trace.js).

Present a per-request timeline from admission through terminal state with evidence age, wait reason, delivery boundary and cancellation result.

**Acceptance** · A user can distinguish local queue, upstream wait and partial delivery by one reference. Missing stages stay unknown.

Use the existing entry point where owned. When shared wiring belongs to G103, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A302 · Expose sample window, process epoch and unavailable data

WAVE: W03
SAU: G102
SUA: apps/console/pages/overview.js apps/console/pages/charts.js apps/console/lib/chart.js tests/refactor/A302/**
HD: C1 C2 C3 C4 T1

Read [`apps/console/pages/charts.js`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/console/pages/charts.js) · [`docs/architecture.md`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/docs/architecture.md).

Expose sample window, process epoch and unavailable data. Plot queue and execution latency separately from first byte.

**Acceptance** · A process restart breaks the series. An empty period does not display zero latency.

Use the existing entry point where owned. When shared wiring belongs to G103, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A303 · Show a schema-driven before and after, units, cross-field errors, pending restart and revert draft

WAVE: W03
SAU: G102
SUA: apps/console/config/** apps/console/pages/config.js tests/refactor/A303/**
HD: C1 C2 C3 C4 T1

Read [`apps/console/config/validate.js`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/console/config/validate.js) · [`config/settings.schema.json`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/config/settings.schema.json).

Show a schema-driven before and after, units, cross-field errors, pending restart and revert draft. Retain invalid edits locally.

**Acceptance** · Supply inconsistent deadlines and a stale revision. No partial save or lost edits. Redact sensitive values.

Use the existing entry point where owned. When shared wiring belongs to G103, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A304 · Bind validated settings to a revision and atomically persist with recoverable error on contention

WAVE: W03
SAU: G102
SUA: components/control/src/ops/settings.cpp components/storage/src/settings_store.cpp tests/refactor/A304/**
HD: C1 C2 C3 C4 T1

Read [`components/control/src/ops/settings.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/control/src/ops/settings.cpp) · [`components/storage/src/settings_store.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/storage/src/settings_store.cpp).

Bind validated settings to a revision and atomically persist with recoverable error on contention.

**Acceptance** · Two edits from the same revision result in one save and one explicit conflict. Locked database leaves prior values intact.

Use the existing entry point where owned. When shared wiring belongs to G103, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A305 · Use an allowlist for local case summaries

WAVE: W03
SAU: G102
SUA: components/integrations/src/redaction.cpp components/control/src/ops/observe.cpp tests/refactor/A305/**
HD: C1 C2 C3 C4 T1

Read [`components/integrations/src/redaction.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/integrations/src/redaction.cpp) · [`components/control/src/ops/observe.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/control/src/ops/observe.cpp).

Use an allowlist for local case summaries. Include versions, terminal categories and steps tried with preview and retention information.

**Acceptance** · Synthetic secret markers in nested headers, URLs and error strings never appear in the support file.

Use the existing entry point where owned. When shared wiring belongs to G103, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## G103 · Integrate operator console and diagnosis

WAVE: W03
SAU: A301 A302 A303 A304 A305
SUA: CMakeLists.txt components/gateway/CMakeLists.txt components/control/CMakeLists.txt components/core/CMakeLists.txt components/network/CMakeLists.txt components/storage/CMakeLists.txt apps/gateway/main.cpp apps/console/app.js config/settings.schema.json docs/architecture.md README.md components/control/src/ops/table.cpp apps/console/index.html apps/console/css/** docs/refactor/evidence/W03/** tests/refactor/integration/W03/**
HD: C1 C2 C3 C4 T2

Use the local console to explain a failed request, preview a configuration change, recover a rejected save and export a minimal incident report.

Check every acceptance case above. Write the measured baseline or integration ledger in the assigned evidence directory. Compare the last accepted revision and this exact build with the same inputs. Use 05-build-test.md and 14-coverage.md. Preserve unsupported labels. Keep reports with the final commit outside the tree to avoid a self-referencing hash.
