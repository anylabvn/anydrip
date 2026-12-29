# Dispatch sequence

| Wave | Boundary | Writers | Gate |
|---|---|---|---|
| [W00](jobs/dot-0.md) | Reproduce the baseline | U100 | G100 |
| [W01](jobs/dot-1.md) | Admission and cancellation | A101 A102 A103 A104 A105 | G101 |
| [W02](jobs/dot-2.md) | Delivery and retry correctness | A201 A202 A203 A204 A205 | G102 |
| [W03](jobs/dot-3.md) | Operator console and diagnosis | A301 A302 A303 A304 A305 | G103 |
| [W04](jobs/dot-4.md) | Startup and recovery | A401 A402 A403 A404 A405 | G699 |

## W00 · G100

Pin the build environment, initial symptom, evidence and the exit checks for the first slice. Review the branch ledger.

## W01 · G101

Use a fake clock and a fixed local endpoint. Admit a burst, cancel queued and running jobs, drain and prove counts, bytes and ownership reconcile to zero.

## W02 · G102

Replay valid, malformed and truncated local responses across all four modes. Compare bytes delivered, allowed attempts, actual effects and client terminal states.

## W03 · G103

Use the local console to explain a failed request, preview a configuration change, recover a rejected save and export a minimal incident report.

## W04 · G699

Start the isolated fixture twice, simulate a missing dependency and a failed upgrade, then restore the last known working local release with no repeated requests.

G699 additionally requires the complete journey in 00. A PASS applies only to its evidenced scope. See 01 for restarts and exact commit order.
