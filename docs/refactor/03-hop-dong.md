# AnyDrip · Proposed contracts

Reconciling a conflict with a shipped format requires a recorded decision before integration. Preserve old readers and fail visibly on unsupported versions.

## C1 · Request

Assign a local reference and monotonic end-to-end deadline at admission. Include queue, execution and allowed waits. Bound requests and bytes. Cancel, expiry, refusal and completion are mutually exclusive terminal outcomes. Release reservations once.

## C2 · Delivery

Distinguish unsent, accepted with unknown effect, first response delivered, completed and truncated. Never replay after delivery or when effect is uncertain. POST requires explicit replay safety. Respect no-retry, authorization denial, quota, Retry-After and provider terms. Never change identity or route to avoid a refusal.

## C3 · Operations

Use schema-owned units and ranges. Validate before applying a versioned settings change and show restart impact. Supervisor owns only its children. Admin stays local. Durable operational evidence excludes raw bodies, credentials, private endpoints and user headers.

## C4 · Verification

Loopback only, ephemeral ports and disposable state. Synthetic finite streams with expected terminal outcomes. Use fixed clocks, measured buffer limits and a controlled local upstream. Compare logical requests, physical attempts and actual effects independently.
