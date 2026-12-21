# G08 Native16 after Xorg READY on Switch Lite

**Cache pressure changed twice.** The client interval had many more retries through the oversized-code buffer. After the authenticated reply the retry rate fell by a factor of about ten, but misses per 1,000 guest instructions rose from 213.583 to 249.208. These counters describe the whole guest on 20 December 2026. They cannot identify the responsible process or isolate time spent in the JIT.

## Evidence and reproduction

[Public totals](endpoints.json) are sufficient to reproduce the READY-to-stop interval. [Detailed measurements](after.json) add five sealed byte cuts, per-period checks, final partial-period counters and a separate GPU check. The public inputs are [Skrillex through READY](../p1-native16-g08-ready-20261220/ready.json) and Exoboot `docs/evidence/p1-g08-native16-physical-20261220/g08-closure.json`. The stage names come from Exoboot `G08-READY-1752.md`, `G08-CLIENT-1837.md` and `G08-CLOSED-1849.md`. The after-delivery snapshot digest and the intermediate runner lengths and hashes were supplied separately from retained observations. The script checks the exact byte ranges against those values. It does not read any snapshot, serial or authentication material or repeat Exoboot's milestone verification.

Run with Python 3.10+ here, setting EVIDENCE to the Skrillex evidence directory and G08 to the Exoboot evidence folder above. Keep LF bytes intact.

~~~sh
python3 -B test_after.py --evidence "$EVIDENCE" "$G08/g08-closure.json"
python3 -O -B test_after.py --evidence "$EVIDENCE" "$G08/g08-closure.json"
python3 -B after.py --evidence "$EVIDENCE" "$G08/g08-closure.json" | cmp endpoints.json -
~~~

The six tests in each mode use public aggregates and artificial records. They exercise equal pair cuts, incomplete samples, changed prefixes, bad counters, altered terminal signatures and extra or mismatched GPU events. Only an authorized local replay needs the retained terminal runner. Supply the **single final file**, 6,760,831 bytes, SHA-256 `0109664e14bb9554b1b9307e4405cdef1cb9c43efe2ff65ba904db5e5fad93cc`.

~~~sh
python3 -B after.py --evidence "$EVIDENCE" "$G08/g08-closure.json" "$FINAL/runner.log" | cmp after.json -
~~~

The terminal replay produced SHA-256 `d96e8ea4714bf505e8beaf52bd8e1e86b375105cf75dfac7ddd82cae4b791647`. The output contains aggregate numbers and digests only. The tool loads the hash-checked [G03 parser](../p1-native11-g03-profile-20261220/runner_slices.py), [G06 interval helper](../p1-native14-g06-profile-20261220/cost.py) and [G07 conservation checks](../p1-native15-g07-profile-20261220/cost.py). It verifies all 34 counter deltas by period and by disjoint stage, the 789-pair READY digest, budget, 999 progress pairs, one terminal pair, sync markers, final counters, stop record and fingerprint. The 1,000-period canonical digest is `142613d3cab74155ce72e3645139c6082cc370e1a8c6f62f3e4c43d1157fdf03`.

## Physical intervals

Each row ends at the last complete pair in the named observation. Times in the first column are observer UTC except for the final host stop. Seconds use the runner's cumulative elapsed counter. The READY anchor is pair 789 at 17:52:26.869092. The clients command was delivered at 17:53:07. Its first following observation is a coarse proxy, not an instruction boundary.

| Observation ending the interval | Pairs | Runner seconds | Retired | Misses | Successful emits | Emitter calls | Overflow retries |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 17:53:26 after delivery | 790–792 | 51.721 | 24,005,676 | 5,863,745 | 5,863,745 | 5,873,419 | 9,674 |
| 18:37:55 authenticated xdpyinfo | 793–957 | 2,667.281 | 1,320,672,034 | 282,072,982 | 282,063,749 | 285,392,013 | 3,328,264 |
| 18:37:57 separate baseline | 958 | 17.022 | 8,006,138 | 1,969,789 | 1,969,683 | 1,971,347 | 1,664 |
| 18:39:16 no later resource | 959–962 | 68.337 | 32,013,087 | 7,834,900 | 7,834,546 | 7,856,413 | 21,867 |
| 18:49:37 unsupported instruction | 963–1,000 | 637.948 | 296,636,842 | 74,092,573 | 74,089,315 | 74,150,773 | 61,458 |
| **READY through stop** | **790–1,000** | **3,442.308** | **1,681,333,777** | **371,833,989** | **371,821,038** | **375,243,965** | **3,422,927** |

The terminal remainder is included once. It retired 508,723 instructions in 63 calls, recorded 112,104 misses, 112,103 emissions, 206 retries and one lift failure. The terminal 15-byte fingerprint matches the archived stop attributed to `D2 C0` (ROL AL, CL) in libXcursor. The attribution rests on the separate original binary inventory. Runner status 5 and process status 3 belong to distinct reporting layers.

### How close are the observation edges?

A progress period spans 8,000,000 to 8,008,191 retired instructions. The authenticated and separate baseline observations are only 1.895 wall seconds apart but straddle a 17.022-second pair. Dividing that full pair's emissions by 1.895 seconds would overstate the rate. [The sync hook](../../../tests/x64_native_fixed_cache_arena.c) logs every 10,000 synchronizations. At a complete logged cut with M markers, intersect [10,000 M, 10,000 M + 9,999] with the adjacent successful-emission counters. The code allows another bucket for a split marker. This brackets the **recorded sequence**, without assigning an exact retirement count or guest event time to a non-atomic sample. The authenticated prefix was already 1,832,881–1,842,880 emits past pair 957. The next prefix was 103,198–113,197 past pair 958. Thus the two logged edges cover an estimated 230,001–249,999 emits despite crossing a 1,969,683-emission period. The sync markers provide no equivalent correction for misses or elapsed time.

## Interpreting the change

* Between dispatch and READY the runner recorded 218.565 misses and 0.347 overflow retries per 1,000 instructions. After READY these reached 221.154 and 2.036. The lookup hit fraction dropped from 54.751% to 50.302%. Fewer lookups per instruction offset much of that change.
* Compare pairs 793–957 and 958–1,000. Misses per 1,000 equal lookup density times the miss fraction. Multiplying each factor's change by the other factor's two-interval mean gives an exact symmetric split before rounding. The increase of 35.625 consists of +22.471 from lookup density and +13.154 from miss fraction. The retry rate fell from 2.520 to 0.252. These are arithmetic contributions, with no causal attribution.
* Pairs 793–957 account for 97.23% of all post-READY retries. Of 210 full periods after READY, the 21 highest retry densities account for 1,274,120 of 3,422,721 retries (37.23%). Peak pair 863 recorded 61,018 retries, yet its throughput was 590,686 IPS, above the post-READY average of 488,432. A high retry count alone is insufficient to identify a slow interval.

### A falsifiable cache hypothesis

After READY the selected empty-entry miss count exceeds retries by eight. The absolute gap never exceeds six per full period. These are **different** events. [The selector](../../../source/x64_native_fixed_cache.h) classifies an empty candidate before emission. [The runner](../../../source/x64_run.c) clears the selected entry's size before trying to emit. [The dense emitter](../../../source/x64_native_fixed_cache_dense.h) retries oversized output in an uncached 64 KiB area, leaving a 4 KiB slot unpublished. A subsequent miss can therefore select an empty slot. The counters lack slot histories. They cannot establish that the same slots or PCs recur.

A separate experiment could preserve an occupied victim when preflight proves a block must use the overflow area, under the same exclusive lease. Clear metadata before any slot write. Keep full validation, stale-code checks, synchronization, invalidation and retirement accounting. Compare identical workloads for 4,096-byte fits and oversized blocks, then count useful hits on the preserved entries. Reject the variant on any execution or accounting mismatch. A reduction in empty classifications alone is insufficient if total misses, emissions and elapsed cost do not improve.

## GPU evidence stays separate

The last READY swap was producer 1,567. The sealed suffix has zero resource frames, cursor updates or readbacks and exactly one reset clear after the terminal pair. Across the entire run VirGL logged 3,174 commands, 3,170 fences, seven closed contexts and zero rejections or backend failures. These are close-only totals. No per-interval submit telemetry was enabled. They do not measure client drawing, application FPS, guest 3D or panel output. The authenticated xdpyinfo result and dispatch of the xmessage supervisor provide no proof of xmessage execution.
