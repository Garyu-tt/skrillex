# Native14 G06 translation costs during Xorg startup

The G06 runner spent **1,319.177 seconds** between the last complete counter
pair in the Xorg dispatch observation and the unsupported instruction. In
those 660,558,281 guest instructions it emitted 143,997,761 blocks and ran
at 500,735 instructions per second (IPS). This is a useful interval for
testing whether a different cache index would reduce repeated translation.
The counters cannot assign CPU time to Xorg or to individual operations.

The [report](cost.json) covers the entire 20 December 2026 run at Skrillex
`5cb0883777e67d136f34a49ddf9641c0df5a9669`. Its 660 periodic pairs and one
terminal pair account for 5,286,739,919 retired instructions, 657,313 calls,
883,765,686 successful emissions and 9,106.408 seconds on the runner clock.
The average was 580,552 IPS. This clock includes waits for diagnostic input.

## What changed late in the run

Each row starts after the preceding observation's last complete pair.
Guest events and runner counters were sampled asynchronously. The labels
come from the G06 dispatch, status and closure evidence in Exoboot
`docs/evidence/p1-g06-native14-physical-20261220`. The logged status was
pending. Neither readiness nor an authenticated client was established.

| Observation at end | Pairs included | Instructions | Seconds | IPS | Successful emits per 1,000 instructions |
| --- | ---: | ---: | ---: | ---: | ---: |
| First prompt | 1–272 | 2,176,988,395 | 3,106.555 | 700,772 | 122.004 |
| Help complete | 273–426 | 1,232,597,046 | 2,327.406 | 529,601 | 187.745 |
| Setup | 427–442 | 128,047,648 | 259.101 | 494,199 | 223.903 |
| Manifests | 443–456 | 112,047,546 | 230.892 | 485,280 | 229.852 |
| Dispatch | 457–578 | 976,501,003 | 1,863.276 | 524,077 | 192.861 |
| Before status input | 579–613 | 280,132,529 | 571.927 | 489,805 | 232.195 |
| Pending response | 614–626 | 104,044,373 | 218.655 | 475,837 | 236.614 |
| Terminal stop | 627–661 | 276,381,379 | 528.595 | 522,860 | 196.591 |

Of the 82 full periods following pair 578, 58 generated at least one
block per five instructions. They took 986.657 of 1,310.901 seconds
(75.27%). This descriptive threshold uses integer counts. Pair 599 took
18.700 seconds for 8,002,135 instructions, the longest period in the run.
It recorded 2,345,058 successful emissions and 1,673 overflow retries.
The terminal pair adds 4,243,551 instructions in 8.276 seconds. It is
included in the last table row and excluded from the 82-period count.

## A concrete next experiment

Pairs 579–661 recorded 327,956,016 lookups, 183,953,684 lookup hits and
144,002,332 misses. Of these misses 143,779,670 (99.84538%) were classified
as PC mismatches. Byte mismatches and changed prefix probes both stayed
at zero. The emitter made 206,888 overflow retries, or 0.14367 per 100
attempts. These are event frequencies. The time spent on each event is
unknown. The 183,950,922 completed-block hits use a different counter.

First measure how many PC misses are recoverable at the existing cache
size. Run a diagnostic shadow index with the same two ways, entry count,
replacement rules and invalidations, changing only the set selection.
Count baseline misses recovered **and** baseline hits lost, keeping all
address, byte, budget and permission checks. Record only aggregate
counters at the existing sample boundaries. A PC mismatch can also be a
first visit or a capacity miss. If the measured net reduction warrants a
timed comparison, disable the shadow and compare equal workloads with
the same controls and guest outputs. Use elapsed ns per instruction and
emissions per 1,000 instructions together. No speedup follows from these
observations alone.

The [G04 analysis](../p1-native12-g04-profile-20261220/README.md) provides
a second example. In the nominal 4.5–5.0 billion window, G04 and G06
recorded 241.231 and 236.142 emissions per 1,000 instructions. In their
unequal final tails the values were 209.343 and 197.825. All 18 complete
nominal windows ended at different actual instruction counts. The two
runs do not establish a performance effect of the implementation changes.

## Reproduction

Use Python 3.9 or later and LF checkouts. Run in this directory with
the sibling G03 parser and G04 metadata present. The public tests use
the published counters and skip five checks requiring private data.

```sh
python3 -B -m unittest -v test_cost
```

Set `G06_TERMINAL` to the directory containing the closed G06 terminal
`snapshot.json` and `runner.log`. These are the only private inputs.
No sibling observations, guest logs or configuration files are opened.
For a separate working directory set `SKR_EVIDENCE` to the Skrillex
`docs/evidence` directory and pass `--evidence "$SKR_EVIDENCE"` to
each invocation of `cost.py`.

```sh
python3 -IB cost.py "$G06_TERMINAL" | cmp - cost.json
python3 -IB cost.py "$G06_TERMINAL" --periods | sha256sum
python3 -B -m unittest -v test_cost
```

The second digest must equal `interval_series_sha256` in the report.
The 661 deltas contain only numeric counters and pair numbers. The
script pins both private inputs, verifies the snapshot's runner entry,
eight prefix sizes and hashes, the shared parser and both G04 references.
It reuses the [v2 parser](../p1-native11-g03-profile-20261220/runner_slices.py)
for pairing, monotonicity, counter partitions and the stop and sync checks.
The 88,376 sync markers have a spacing of 10,000. Only the terminal sync
total is exact. Interval emission counts come from the cumulative fixed
cache counters. All 34 counter deltas sum to the same totals across
individual periods and the eight observation intervals.
