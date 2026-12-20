# Native16 G08 from Xorg dispatch to the first observed READY

This analysis stops at a **nonterminal** prefix on 20 December 2026.
It measures the mixed guest workload between the complete counter pairs
at the dispatch observation and the sixth status response. The public
G08 evidence in Exoboot establishes the milestone labels separately.
This tool checks numerical accounting. It makes no claim about client
execution, display contents, guest 3D or final process status.

## Reproduction

Use Python 3.10+ and byte-preserving public checkouts. Set EVIDENCE to
Skrillex docs/evidence and G08 to Exoboot
docs/evidence/p1-g08-native16-physical-20261220. Run in this directory.

~~~sh
python3 -B test_ready.py --timeline "$G08/g08_timeline_02.py" --evidence "$EVIDENCE"
~~~

The tests use generated streams and the pinned public helpers. They check
nested hashes, ordering, identity, terminal and accounting failures, sync
markers, dispersion and an observation with extra markers after a pair.

For an authorized local replay supply **one** retained runner.log through
READY and seven retained snapshot.json files in the exact order below.
The variables name completed observation directories. No guest log,
live reader configuration or terminal record is needed.

~~~sh
python3 -B ready.py --timeline "$G08/g08_timeline_02.py" --evidence "$EVIDENCE" \
  "$READY/runner.log" "$DISPATCH/snapshot.json" \
  "$P1/snapshot.json" "$P2/snapshot.json" "$P3/snapshot.json" \
  "$P4/snapshot.json" "$P5/snapshot.json" "$READY/snapshot.json"
~~~

The default output is aggregate JSON. Add --periods to obtain just the
numeric counter differences from origin through pair 789. Their canonical
SHA-256 is in the report. The output contains no instruction addresses,
paths, guest text or raw log rows.

## Boundaries and checks

| Exoboot public record | Observation | Last pair | New periods since previous cut |
| --- | --- | ---: | ---: |
| G08-DISPATCH-1654 | Supervisor dispatch | 576 | — |
| G08-STATUS-1720 | Pending 1 | 625 | 49 |
| G08-STATUS-1720 | Pending 2 | 672 | 47 |
| G08-AIGLX-1739 | Pending 3 | 714 | 42 |
| G08-AIGLX-1739 | Pending 4 | 745 | 31 |
| G08-READY-1752 | Pending 5 | 771 | 26 |
| G08-READY-1752 | READY | 789 | 18 |

The public records pin all seven metadata digests, pair numbers, retired
totals and call counts. Each metadata record in turn seals its exact
runner prefix length and SHA-256. Dispatch, pending 4 and READY also have
directly published runner pins. A later or truncated file fails even if
it contains the expected complete pairs.

From the hash-checked public g08_timeline_02.py the tool compiles only
CACHE, RUNTIME, pairs and sequence, substituting the same local error
check. It never imports the private reader. The shared validator checks
the whole stream once. Further checks cover nonterminal status, budget,
sync cadence and published interval totals. The [G06 helper](../p1-native14-g06-profile-20261220/cost.py)
and [G07 helper](../p1-native15-g07-profile-20261220/cost.py) calculate
interval differences and conserve 34 counters both by individual periods
and by the initial prefix plus six disjoint intervals.

A boundary is the last complete pair ending within a pinned byte prefix.
Extra synchronization markers cannot move that cut. Periods retire
8,000,000 to 8,008,191 instructions. The observations are non-atomic and
the status requests are discrete. The fifth response was pending and the
sixth was ready. The transition could precede its observation. Neither
the dispatch cut nor the final counter edge timestamps the exact event.
Runner elapsed time includes other guest work and any pauses in the
measured interval. It cannot isolate Xorg or JIT CPU time.

Interval rates divide summed counts by summed retired instructions.
The dispersion fields give the minimum, maximum, arithmetic mean and
population standard deviation of **per-period** rates per 1,000 retired
instructions. All periods have equal statistical weight. Successful
emissions and actual emitter calls differ because calls include overflow
retries. The third-poll split describes a possible workload change.
The first three pending labels also exist in the [G07 summary](../p1-native15-g07-profile-20261220/cost.json).
Those intervals differ in instruction count, timing and possibly executed
work. G07 had no comparable READY endpoint. Neither comparison estimates
a causal speedup.

## Physical measurements

The [aggregate report](ready.json) covers the original G08 Native16
workload on Switch Lite through the [first observed READY](https://github.com/Garyu-tt/exoboot/blob/52d30bda635e89997b75f28b2c122b2e25c09b9c/docs/evidence/p1-g08-native16-physical-20261220/G08-READY-1752.md).
From pair 576 to 789 the guest retired **1,704,860,103 instructions in
3,453.714 runner seconds**, or 493,631 IPS. These are sample boundaries.
The server could be ready before it was polled.

| Ending observation | Retired | Seconds | IPS | Emits per 1,000 | Emitter calls per 1,000 | Lookup hits |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Pending 1 | 392,214,672 | 822.532 | 476,838 | 236.305 | 236.559 | 52.040% |
| Pending 2 | 376,172,376 | 745.463 | 504,616 | 208.656 | 209.011 | 57.735% |
| Pending 3 | 336,179,412 | 655.539 | 512,829 | 201.110 | 201.468 | 57.708% |
| Pending 4 | 248,110,453 | 479.967 | 516,932 | 201.709 | 202.171 | 58.181% |
| Pending 5 | 208,113,152 | 419.591 | 495,990 | 215.448 | 215.754 | 53.466% |
| READY | 144,070,038 | 330.621 | 435,756 | 270.359 | 270.771 | 43.251% |

Across these 213 periods, 371,986,560 of the 372,622,487 cache misses
were classified as PC mismatches (99.829%). This classification alone
cannot predict the hit rate of another index or associativity. The
372,616,161 successful emissions used 373,207,404 emitter calls.
The difference of 591,243 matches the overflow retry count. Successful
emissions per 1,000 retired instructions ranged from 114.591 to 298.765
per period, with population standard deviation 44.814.

Pairs 772–789 combine the largest aggregate emission rate with the
lowest hit fraction and throughput of the six intervals. Preserve this
late interval alongside the first 49 periods after dispatch when testing
index changes. The counters neither identify reusable guest PCs nor
measure the time an alternative cache would save. Any physical speedup
requires a separately controlled comparison.

The regular and optimized Python runs gave identical ready.json bytes
(SHA-256 `198104a73dca27be8c8c5f1bb030a88121783630bd48c5a4d65bc78b78c2225e`).
Five synthetic tests passed in both modes. The numeric 789-period output
matched the separate digest in the report.
