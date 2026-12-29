# AnyDrip · W02 · Delivery and retry correctness

Replay valid, malformed and truncated local responses across all four modes. Compare bytes delivered, allowed attempts, actual effects and client terminal states.

## A201 · Recognize complete events, pending fields, declared completion and explicit errors independently

WAVE: W02
SAU: G101
SUA: components/gateway/src/inspect/sse_events.cpp tests/refactor/A201/**
HD: C1 C2 C3 C4 T1

Read [`components/gateway/src/inspect/sse_events.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/inspect/sse_events.cpp).

Recognize complete events, pending fields, declared completion and explicit errors independently. Bound unfinished event data.

**Acceptance** · Split UTF-8 and CRLF at every boundary. A missing required terminator is incomplete. A comment is never content.

Use the existing entry point where owned. When shared wiring belongs to G102, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A202 · Validate the declared response shape and media type with separate invalid, empty, unsupported and upstream-error states

WAVE: W02
SAU: G101
SUA: components/gateway/src/inspect/json_check.cpp components/gateway/src/inspect/body.cpp components/gateway/src/inspect/classify.cpp tests/refactor/A202/**
HD: C1 C2 C3 C4 T1

Read [`components/gateway/src/inspect/json_check.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/inspect/json_check.cpp) · [`components/gateway/src/inspect/classify.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/inspect/classify.cpp).

Validate the declared response shape and media type with separate invalid, empty, unsupported and upstream-error states.

**Acceptance** · Test empty 204, malformed 200, structured denial and legitimate empty content. Preserve meaningful status without raw bodies.

Use the existing entry point where owned. When shared wiring belongs to G102, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A203 · Apply one explicit replay decision with method, opt-out, prior delivery, effect certainty, allowed attempts and remaining deadline

WAVE: W02
SAU: G101
SUA: components/gateway/src/input/completion.cpp tests/refactor/A203/**
HD: C1 C2 C3 C4 T1

Read [`components/gateway/src/input/completion.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/input/completion.cpp).

Apply one explicit replay decision with method, opt-out, prior delivery, effect certainty, allowed attempts and remaining deadline. Stop on denial.

**Acceptance** · Simulate an accepted POST with lost acknowledgment and a stream cut after one byte. Both yield one upstream effect. Honor rate-limit wait.

Use the existing entry point where owned. When shared wiring belongs to G102, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A204 · Declare bounded buffering and commit behavior for passthrough, initial, full and adaptive

WAVE: W02
SAU: G101
SUA: components/gateway/src/exchange.cpp components/gateway/src/exchange.hpp tests/refactor/A204/**
HD: C1 C2 C3 C4 T1

Read [`components/gateway/src/exchange.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/exchange.cpp) · [`components/gateway/src/input/config.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/gateway/src/input/config.cpp).

Declare bounded buffering and commit behavior for passthrough, initial, full and adaptive. Expose when a guarantee cannot be provided.

**Acceptance** · Cross the configured byte bound with a slow consumer. Never silently change a full-response promise or merge two attempts.

Use the existing entry point where owned. When shared wiring belongs to G102, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## A205 · Expose typed local connect, first-byte, idle and overall timeout categories without copying request contents

WAVE: W02
SAU: G101
SUA: components/network/src/errors.cpp components/network/src/telemetry.cpp tests/refactor/A205/**
HD: C1 C2 C3 C4 T1

Read [`components/network/src/errors.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/network/src/errors.cpp) · [`components/network/src/telemetry.cpp`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/components/network/src/telemetry.cpp).

Expose typed local connect, first-byte, idle and overall timeout categories without copying request contents.

**Acceptance** · Inject each timeout separately in loopback. A local deadline cannot be exceeded by a nested wait.

Use the existing entry point where owned. When shared wiring belongs to G102, name the exact caller, data and failure transition in NEXT. Add a regression in the owned tree with one changed input beyond the cited example. Record expected vs actual and protect the old path until the replacement passes.

## G102 · Integrate delivery and retry correctness

WAVE: W02
SAU: A201 A202 A203 A204 A205
SUA: CMakeLists.txt components/gateway/CMakeLists.txt components/control/CMakeLists.txt components/core/CMakeLists.txt components/network/CMakeLists.txt components/storage/CMakeLists.txt apps/gateway/main.cpp apps/console/app.js config/settings.schema.json docs/architecture.md README.md components/gateway/src/input/relay.hpp components/gateway/include/anydrip/gateway/guard.hpp docs/refactor/evidence/W02/** tests/refactor/integration/W02/**
HD: C1 C2 C3 C4 T2

Replay valid, malformed and truncated local responses across all four modes. Compare bytes delivered, allowed attempts, actual effects and client terminal states.

Check every acceptance case above. Write the measured baseline or integration ledger in the assigned evidence directory. Compare the last accepted revision and this exact build with the same inputs. Use 05-build-test.md and 14-coverage.md. Preserve unsupported labels. Keep reports with the final commit outside the tree to avoid a self-referencing hash.
