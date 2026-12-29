# AnyDrip · W04 · Startup and recovery

Start the isolated fixture twice, simulate a missing dependency and a failed upgrade, then restore the last known working local release with no repeated requests.

## A401 · Distinguish configured endpoint, port conflict and actual child readiness

WAVE: W04
SAU: G103
SUA: apps/supervisor/network.mjs apps/supervisor/gateway-process.mjs tests/refactor/A401/**
HD: C1 C2 C3 C4 T1

Read [`apps/supervisor/network.mjs`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/supervisor/network.mjs).

Distinguish configured endpoint, port conflict and actual child readiness. Never terminate an unrelated process.

**Acceptance** · Bind a fixture port in advance. Show a conflict, leave the owner untouched and close only owned handles.

Use the existing entry point where owned. When shared wiring belongs to G699, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A402 · Bound restart attempts, expose failure reason and preserve explicit operator stop through delayed callbacks

WAVE: W04
SAU: G103
SUA: apps/supervisor/manager.mjs apps/supervisor/child-process.mjs tests/refactor/A402/**
HD: C1 C2 C3 C4 T1

Read [`apps/supervisor/manager.mjs`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/supervisor/manager.mjs) · [`apps/supervisor/child-process.mjs`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/supervisor/child-process.mjs).

Bound restart attempts, expose failure reason and preserve explicit operator stop through delayed callbacks.

**Acceptance** · Crash a synthetic child repeatedly. A requested stop cancels pending starts and orphaned watchers.

Use the existing entry point where owned. When shared wiring belongs to G699, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A403 · Model staged local artifacts, compatibility, readiness and previous selection

WAVE: W04
SAU: G103
SUA: apps/supervisor/releases-state.mjs apps/supervisor/releases.mjs tests/refactor/A403/**
HD: C1 C2 C3 C4 T1

Read [`apps/supervisor/releases-state.mjs`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/apps/supervisor/releases-state.mjs).

Model staged local artifacts, compatibility, readiness and previous selection. Promote only after a health check.

**Acceptance** · Interrupt a local staged update. Reopen the previous artifact and configuration without fetching a new release.

Use the existing entry point where owned. When shared wiring belongs to G699, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A404 · Replace stale package assumptions with explicit artifact and fixture paths

WAVE: W04
SAU: G103
SUA: tests/integration/managed.py tests/console/** tests/refactor/A404/**
HD: C1 C2 C3 C4 T1

Read [`tests/integration/managed.py`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/tests/integration/managed.py) · [`docs/architecture.md`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/docs/architecture.md).

Replace stale package assumptions with explicit artifact and fixture paths. Exercise only isolated startup, readiness and shutdown.

**Acceptance** · Run from a path with spaces and missing optional assets. Missing required files produce a concrete startup diagnosis.

Use the existing entry point where owned. When shared wiring belongs to G699, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A405 · Use a minimal offline container fixture to check writable state, local-only admin visibility, persistence and clean shutdown

WAVE: W04
SAU: G103
SUA: tests/packaging/** docker/README.md tests/refactor/A405/**
HD: C1 C2 C3 C4 T1

Read [`docker/README.md`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/docker/README.md) · [`docker/docker-compose.yml`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/docker/docker-compose.yml).

Use a minimal offline container fixture to check writable state, local-only admin visibility, persistence and clean shutdown. Keep external services disabled.

**Acceptance** · Reopen an isolated volume, then try a read-only copy. Report the permission problem without modifying the original.

Use the existing entry point where owned. When shared wiring belongs to G699, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## G699 · Integrate startup and recovery

WAVE: W04
SAU: A401 A402 A403 A404 A405
SUA: CMakeLists.txt components/gateway/CMakeLists.txt components/control/CMakeLists.txt components/core/CMakeLists.txt components/network/CMakeLists.txt components/storage/CMakeLists.txt apps/gateway/main.cpp apps/console/app.js config/settings.schema.json docs/architecture.md README.md apps/supervisor/start.mjs apps/supervisor/runtime.mjs apps/launcher/** docs/console-design.md docs/refactor/evidence/W04/** tests/refactor/integration/W04/**
HD: C1 C2 C3 C4 T2

Start the isolated fixture twice, simulate a missing dependency and a failed upgrade, then restore the last known working local release with no repeated requests.

Check every acceptance case above. Write the measured baseline or integration ledger in the assigned evidence directory. Compare the last accepted revision and this exact build with the same inputs. Use 05-build-test.md and 14-coverage.md. Preserve unsupported labels. Keep reports with the final commit outside the tree to avoid a self-referencing hash.

Repeat the end-to-end journey. Send synthetic requests through a private loopback router fixture. Saturate the local queue, cancel one waiter, interrupt a stream before and after first delivery, respect a refusal and recover the local service with an accurate incident timeline. Review every open lane, compatibility, rollback and support claim. Produce a release recommendation with unresolved blockers. No release or merge.
