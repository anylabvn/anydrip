# Build and verification

Use a disposable build clone and preapproved local dependencies. No external or production traffic, live credentials, public proxy collection, identity rotation, bypass of usage limits or real account automation. Keep existing state and ports untouched. Use isolated local test doubles on port zero. Run only reviewed offline tests with networking restricted to loopback.

## Per wave

Use a clean, detached build clone of the exact candidate. Resolve pinned dependencies with the repository's documented method inside an isolated environment. Review scripts before execution. Run applicable commands below in order from its root. Provide the local fixture services before an integration command. Run native-only lanes on the required platform. Record OS, tools and revisions. Use `git diff --check BASE HEAD` with the actual wave base. Re-run after every gate fix.

```sh
python3 scripts/check_architecture.py && python3 scripts/check_settings.py
node tests/console/schema_paths.mjs
cmake -S . -B out/work-gate -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build out/work-gate
ctest --test-dir out/work-gate --output-on-failure -R '^(architecture|settings_usage|settings|storage|control|unit)$'
```

## Evidence policy

Required for a wave are the build and regression suite for touched boundaries, each writer proof and the integrated scenario in [06](06-dot.md). A missing required lane blocks that gate. Explicitly optional hardware, account or platform cells remain UNVERIFIED and cannot justify a release claim. Record failure, skip reason, runner needed and next command separately. No public service calls.

Count admitted, queued, cancelled, expired, rejected and completed requests, actual upstream effects, peak reserved bytes, queue p95, first-byte p95, truncated responses and unreleased resources. State the process start and sample count.

Capture a failing control before the change, a successful result after it and a fresh-input repeat. Retain sanitized raw output and input digests under `../reports`. Review tracked generated files separately. Never overwrite a user's existing install.
