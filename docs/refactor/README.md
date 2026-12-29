# AnyDrip · Refactor and product completion

Send synthetic requests through a private loopback router fixture. Saturate the local queue, cancel one waiter, interrupt a stream before and after first delivery, respect a refusal and recover the local service with an accurate incident timeline.

**Proposed plan** from [anylabvn/anydrip · main · c652bfba](https://github.com/anylabvn/anydrip/tree/c652bfba31118d34f67a17be3cd729f1cec58ce9). The planning branch `feature/refactor-reliability` changes documentation and its local coordination tools only. All 20 product assignments remain open. 26 cards include the baseline writer and 5 integration gates.

Start with [the audit](11-audit.md), [the user problems](13-support.md) and [the source trails](12-sources.md). Record real results before claiming a capability.

| Wave | Outcome | Writers | Gate |
|---|---|---|---|
| [W00](jobs/dot-0.md) | Reproduce the baseline | U100 | G100 |
| [W01](jobs/dot-1.md) | Admission and cancellation | A101 A102 A103 A104 A105 | G101 |
| [W02](jobs/dot-2.md) | Delivery and retry correctness | A201 A202 A203 A204 A205 | G102 |
| [W03](jobs/dot-3.md) | Operator console and diagnosis | A301 A302 A303 A304 A305 | G103 |
| [W04](jobs/dot-4.md) | Startup and recovery | A401 A402 A403 A404 A405 | G699 |

## Reading order

- [00 · Product brief](00-brief.md)
- [01 · Operating rules](01-luat-giao-viec.md)
- [02 · Code map](02-cay-thu-muc.md)
- [03 · Contracts](03-hop-dong.md)
- [04 · Extension seam](04-plugin.md)
- [05 · Build and test](05-build-test.md)
- [06 · Wave order](06-dot.md)
- [07 · Branch and PR ledger](07-nhanh-cu-dang-doc.md)
- [08 · Templates](08-khuon.md)
- [09 · Capability ledger](09-bang-tinh-nang.md)
- [10 · Experience](10-app.md)
- [11 · Baseline findings](11-audit.md)
- [12 · Research](12-sources.md)
- [13 · Support cases](13-support.md)
- [14 · Coverage and rollback](14-coverage.md)

## Tool check

```sh
python3 docs/refactor/job.py validate
python3 docs/refactor/job.py wave
python3 docs/refactor/job.py brief U100
python3 docs/refactor/code/test_job.py
```

The last command uses temporary local repositories. [Acceptance vectors](code/vectors.json) specify work to perform. A passing scheduler test says nothing about the product build.
