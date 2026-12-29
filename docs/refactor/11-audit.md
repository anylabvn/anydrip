# Baseline review · 2026-12-30

[anylabvn/anydrip · c652bfba31118d34f67a17be3cd729f1cec58ce9](https://github.com/anylabvn/anydrip/tree/c652bfba31118d34f67a17be3cd729f1cec58ce9). File counts indicate Git blob comparisons on the inspected snapshot. They do not indicate runtime coverage. Findings from inspection and executed checks are separated from the proposed remedies in [13](13-support.md). No user frequency is inferred.

1. 283/304 blobs matched. The baseline has a C++20 gateway, Node supervisor, static console, SQLite state and a rootless container path. Review the dated rewrite as prior design context. Keep this new planning branch isolated from that work area and all running services.

2. scripts/check_architecture.py passed seven component boundaries, scripts/check_settings.py passed 129 keys and tests/console/schema_paths.mjs reported 129 keys in 20 groups over six areas. Node syntax checked console and supervisor files. This is static evidence only.

3. components/gateway/src/input/admission.cpp permits some inference POSTs into the retry policy. completion.cpp, scheduler.cpp and inspect/sse_events.cpp already implement handling. Test the effect boundary, not just byte counts. An unobserved response does not prove absence of upstream effects.

4. docs/architecture.md describes separate router retries, process-lifetime metrics and a legacy managed.py packaging path. Compare the actual packaged artifact. Do not label a restart as a period of zero failures.

5. No C++ build, live traffic, account, real router, browser or container test was run. Keep personal and provider data out of fixtures.

## Primary files

[`README.md`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/README.md) · [`docs/architecture.md`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/docs/architecture.md) · [`docs/console-design.md`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/docs/console-design.md) · [`plans/261225-1343-goal-driven-rewrite/contract.md`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/plans/261225-1343-goal-driven-rewrite/contract.md) · [`config/settings.schema.json`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/config/settings.schema.json)

[Detailed paths per behavior](02-cay-thu-muc.md) · [prior work](07-nhanh-cu-dang-doc.md)
