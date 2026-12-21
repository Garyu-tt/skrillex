# Native15 G07 translation activity around Xorg dispatch

The physical run on 20 December 2026 recorded **258,250,675 successful
emissions in 2,393.817 runner seconds** between the dispatch cut and the
unsupported instruction. That is 211.511 emissions per 1,000 retired guest
instructions. The counters cover the whole guest. They cannot isolate Xorg,
price an individual translation or attribute a percentage of elapsed time to
the JIT, cache synchronization, validation or execution.

## What the counters show

The [report](cost.json) divides the run into ten disjoint intervals using
the last complete runtime and fixed-cache pair in each observation. The
four intervals following pair 576 are below. All three Xorg checks remained
pending. The earlier **readiness** label means that the help check finished.
There was no evidence of a ready X server or an authenticated client.

| Ending observation | Pairs | Retired | Runner seconds | IPS | Emits per 1,000 | Lookup hits |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| First pending | 577–622 | 368,170,068 | 753.590 | 488,555 | 234.847 | 52.408% |
| Second pending | 623–675 | 424,191,446 | 829.108 | 511,624 | 208.373 | 57.599% |
| Third pending | 676–717 | 336,140,035 | 643.116 | 522,674 | 198.200 | 58.320% |
| Terminal stop | 718–729 | 92,476,806 | 168.004 | 550,445 | 181.387 | 63.559% |

Of 152 full periods after dispatch, 87 reached the [G06](../p1-native14-g06-profile-20261220/)
threshold of one emission per five retired instructions. Those periods took
1,473.123 of 2,384.387 seconds (61.782%). The tail at pair 729 adds
4,425,957 instructions and 9.430 seconds to the last row only.

The slowest period per instruction was 670 (424,436 IPS), while 598 led
in emissions per 1,000 (296.285). Scanning all 145 overlapping eight-period
windows gives two regions worth replaying.

| Maximum per instruction | Pairs | Retired | Seconds | IPS | Emits per 1,000 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Successful emissions | 592–599 | 64,033,008 | 140.183 | 456,780 | 267.468 |
| Elapsed time | 670–677 | 64,024,049 | 140.589 | 455,399 | 261.032 |

These are descriptive extremes selected after the run. The latter window
straddles the second pending observation. Snapshots 57 and 58 both cut at
pair 675, so the counters cannot resolve the operation between them.

## Which change to measure

After dispatch, 596,022,142 lookups gave 337,766,036 lookup hits and
258,256,106 misses. Completed-block hits numbered 337,760,713. A different
PC in the selected entry accounted for 257,787,862 misses (99.81869%).
This classification in [the cache](../../../source/x64_native_fixed_cache.h)
does not distinguish compulsory misses, capacity effects and set conflicts.
There were 438,996 overflow retries and 11 lift failures. No changes were
observed on the prefix probes. Total syncs matched successful emissions
across the entire run.

The late interval also had **96,806,611 full-fetch hits** and 622,158,021
full fetches. The hit count is 15.56% of the fetch count. The denominators
differ because the [runner](../../../source/x64_run.c) can fetch without a
cache lookup. Even though the tail-skip count equals the full-hit count,
the former counts entry checks. The counters cannot tell which entries
would qualify for memory-boundary lookahead. Measure eligible full hits,
short or changed fallbacks and resulting fetch lengths on matched replays.
Require matching retirement, status, code validation and final state before
crediting any change in elapsed time.

For a narrower comparison, the [G06 summary](../p1-native14-g06-profile-20261220/cost.json)
provides the same labels from dispatch through the **first** pending
response. Its pairs 579–626 cover 384,176,902 instructions in 790.582
seconds (485,942 IPS, 233.392 emissions per 1,000). The first G07 row
above includes 16,006,834 fewer instructions. Neither the work nor the
exact phase edges are matched. The shorter time does not establish a
speedup. Later statuses make the two complete tails especially different.

## Verification

Public numerical and synthetic tests need only Python 3 and these files.

~~~sh
python3 -B test_cost.py
~~~

For an authorized local replay, set OBS to a completed G07 observation
directory, EVIDENCE to the Skrillex docs/evidence directory and CLOSURE to
Exoboot docs/evidence/p1-g07-native15-physical-20261220/g07-closure.json.
Use byte-preserving checkouts. Run in this directory.

~~~sh
python3 -B cost.py "$OBS" "$CLOSURE" --evidence "$EVIDENCE" | cmp - cost.json
python3 -B cost.py "$OBS" "$CLOSURE" --evidence "$EVIDENCE" --periods | sha256sum
~~~

The private replay opens only snapshot.json and runner.log in each of 64
observations. It verifies all runner sizes, digests and raw prefixes against
the closed terminal copy. Public Exoboot milestone hashes identify the nine
intermediate cuts. A separate digest covers the ordered lists of snapshot
hash, runner size, runner hash and last complete pair. This projection
does not revalidate the request chain or guest milestone contents. Seven
adjacent observations share a complete pair. Observations 63 and 64 carry
identical final runner bytes. The code counts that stop once.

The pinned [v2 parser](../p1-native11-g03-profile-20261220/runner_slices.py)
validates 728 periodic pairs, the final pair and 100,729 sync markers.
Every periodic delta contains 8,000,000 to 8,008,191 instructions. The
algorithm rounds down to the last complete pair without interpolation.
The next pair bounds counter granularity, while observation delays and
non-atomic collection leave event timing uncertain. The 729 intervals and
ten stages each conserve all 34 counters, including results checked against
calls. The final public closure agrees with 5,831,241,971 retired
instructions, 723,414 calls and 1,007,294,290 emissions. The optional
numeric series has SHA-256
6d8da07130a636c806573a4269dd5494e5e3b4cde2fd1c345b7802d4391fe95e.
