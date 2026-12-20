# Directional changes in two-way Xorg TB hits

Page XOR both saved misses and lost hits in **each** of three old Xorg
help traces. Even on the best trace by net count, it lost at least five
hits. In the first trace, where total misses increased, it still saved
at least four misses. These conclusions use the retained aggregates
alone. No guest, QEMU or physical machine was run for this analysis.

The [original study](../p1-native12-xorg-tb-20261220/README.md) at
Skrillex commit be3c5a5 compared miss totals and each model's disagreements
with a fully associative cache. It did not tabulate the overlap between
two different set indices. Here a saved miss means a stock miss and a
Page XOR hit on the same TB start. A lost hit means the reverse. Both
models have 768 sets of two entries, with a cold start in each trial.

| Trial | Saved misses, inclusive | Lost hits, inclusive | Exact saved minus lost |
| --- | ---: | ---: | ---: |
| 1 | 4–1,970 | 5,105–7,071 | −5,101 |
| 2 | 672–1,939 | 3–1,270 | +669 |
| 3 | 2,097–3,212 | 5–1,120 | +2,092 |

The endpoints move together. For example, 672 saved and 3 lost have
the same difference as 1,939 saved and 1,270 lost. The intervals are
logical bounds from counts. Address and LRU constraints may restrict
the endpoints further. The JSON also covers Mixed and Fold10.
It cannot evaluate an index absent from the archived data.

## Derivation and a retained subset

Each of the 713,078 references belongs to exactly one of three groups.
First references account for 4,113 compulsory misses shared by both
models. The 1,536-entry fully associative LRU (FA) hits on 708,924
references and misses on 41 additional repeat references. The archived
columns give a model's miss count on the FA hits directly. On the 41
repeat FA misses, its miss count is 41 minus its hits on FA misses.

In a group of n references, let s and p be stock and Page XOR misses.
The overlap ranges from max(0, s+p−n) to min(s, p) using only those
two counts. Subtract the overlap from s for saved misses and from p
for lost hits. Add the separate bounds for the two repeat groups.

For trial 2, FA hits contain 1,932 stock misses and 1,260 Page XOR
misses. Page XOR saved at least 672. The **41 repeat FA misses**
contain 10 stock hits and 7 Page XOR hits, forcing at least 3 losses.
The same subset has 4 versus 8 hits in trial 1 and 9 versus 4 in
trial 3. This split proves both directions even where the net count
alone could be explained by changes in only one direction.

The recorder in be3c5a5 used an anonymous memory file. It retained
digests and aggregate counters, with no ordered PC array or per-event
miss flags. Exact historical overlap, time slices and a new subsample
of those streams are unavailable. A future recorder could accumulate
the two directional counts while the two miss flags are live and
retain only those counts and the input seals.

## Model checks and limits

The stock function is (pc >> 1) XOR (pc >> 7). Page XOR additionally
XORs (pc >> 12) and (pc >> 23). Reduction modulo 1,536 then modulo 768
equals direct reduction modulo 768. In Skrillex 5a934db, the selection
and touch routines in source/x64_native_fixed_cache.h probe both ways,
prefer the first vacant way, then choose the stored victim bit. A touch
makes the other way the next victim. In source/x64_run.c a miss clears
the chosen entry before emission. Replacement state changes on successful
publication or a successful executed hit. An overflow beyond the dense
4,096-byte slot does not publish. Only the successful, always-cacheable
PC-only case is equivalent to the two-way LRU used by the old recorder.

The tests exhaust all pairs of binary outcome vectors through length
six. They also compare a two-way victim model with ordered LRU on a
deterministic synthetic stream and three strided subsets. Two synthetic
eight-reference examples have identical relevant counts, FA outcomes
and first-seen tag order. Their exact (saved, lost) counts differ,
(0, 0) and (1, 1). The test exercises failed touches and vacant slots
separately. Synthetic examples are excluded from the historical bounds.

All three ASLR-enabled runs differ in both PC and tag-order digests.
Each comparison stays within a single run. QEMU translation blocks can
cross Skrillex block boundaries. The recorder excludes byte validation,
permissions, system opcodes as a separate execution path, invocation
budgets, invalidation, overflow, publication costs and synchronization.
These bounds say nothing quantitative about Switch speed or real
Skrillex hits. They do not justify selecting Page XOR as a default.

## Reproduction

Python 3.9 or later and the sealed LF result from the original study
are sufficient. Both commands default to the sibling evidence directory.
To use another directory set XORG_TB_RESULT to the original result.json
and pass that file to exchange.py. The input SHA-256 is
0140543f901f9bbb342a0fff2e5fbdef58933fc8e3cc440fcc0d87c3109403cd.

~~~sh
export XORG_TB_RESULT=../p1-native12-xorg-tb-20261220/result.json
python3 -B -m unittest -v test_exchange
python3 -IB exchange.py "$XORG_TB_RESULT" | cmp - exchange.json
~~~
