# Support matrix and rollback

Test a known-good input, a near miss and an interruption for each row independently. Record version, environment, result, proof, recovery and remaining limits. Never extrapolate across cells. Rows start UNVERIFIED unless a matching dated record is attached.

| Context | Required split | Recovery to demonstrate |
|---|---|---|
| Runtime | Windows x64, isolated container candidate, cold restart | Keep startup and readiness separate |
| Admission | Burst, byte cap, slow consumer, cancel, deadline | Reconcile local reservations once |
| Protocol | JSON, SSE, empty body, explicit error, truncation | Report actual delivery state without fabricating completion |
| Modes | Passthrough, initial, full and adaptive | Enforce the declared bound and explain a rejected mode |
| Policy | Unauthorized, quota, Retry-After, opt-out, uncertain effect | Respect refusal and avoid repeated effects |
| Operations | Locked DB, config conflict, stale console, failed child | Restore previous valid state and expose incident history |

## Rollback rehearsal

Close admission and drain the isolated workload. Restore the previous local release and a verified copy of settings. Reopen the synthetic store, check readiness and explicitly reconcile in-flight operations. Never restart requests to conceal a partial result.

Compare the saved state to the restored state and list any irreversible effect. If the comparison fails, stop the rollout and preserve the original with an actionable support case.
