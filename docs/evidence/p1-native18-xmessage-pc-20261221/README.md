# Two placement functions for the xmessage working set

On three new [isolated xmessage checks](../p1-native18-xmessage-20261221/README.md)
the two-bank **reverse** model reduced PC misses from 215,002 to
100,837 (53.10%) and tag comparisons from 12,314,827 to 11,645,153
(5.44%). The other bank order had 66 fewer misses but performed 654,440
more comparisons. This makes the mixed-first order worth testing with
the actual Skrillex emitter. These counts describe the following PC-only
model on QEMU user-mode translation blocks (TBs).

## Paired observations

Each trial mapped the original x86-64 Ubuntu client's 520×140 window at
(40,40) on a private 1280×720 Xvfb screen, in both native and QEMU runs.
Both returned zero. The server warned about ownership of its isolated
/tmp/.X11-unix directory. All three original client checks passed. Each
QEMU stream had 2,647,806 entries and 14,644 distinct starting PCs.
The three order-sensitive PC digests differ. This establishes distinct
streams, with no assumption that the runs are statistically independent.

| Policy | Misses 1 | Misses 2 | Misses 3 | Total misses | Total tag checks | Saved | Lost |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| stock2 | 68,586 | 70,014 | 76,402 | 215,002 | 12,314,827 | 0 | 0 |
| mixed2 | 68,338 | 75,681 | 68,140 | 212,159 | 11,678,469 | 122,863 | 120,020 |
| stock4 | 39,897 | 36,605 | 38,137 | 114,639 | 20,534,973 | 113,447 | 13,084 |
| mixed4 | 34,867 | 43,390 | 36,653 | 114,910 | 19,983,531 | 131,622 | 31,530 |
| skew | 32,194 | 34,119 | 34,458 | 100,771 | 12,299,593 | 131,054 | 16,823 |
| reverse | 32,192 | 34,169 | 34,476 | 100,837 | 11,645,153 | 130,981 | 16,816 |

Saved counts positions that missed in stock2 and hit under the alternative.
Lost counts positions that hit in stock2 and missed under the alternative.
For example reverse saved 130,981 and lost 16,816 for a net reduction of
114,165. The unpaired totals obscure these changes. Merely switching the
two-way index to mixed caused more misses in trial 2.

## Placement

Every policy starts empty and has 1,536 entries. All six process every
event, including loader activity, in the same order within a trial.

- stock2 and stock4 use the current PC expression (PC shifted right
  by one XOR PC shifted right by seven) modulo 768 or 384 sets.
  mixed2 and mixed4 substitute the [previously tested 64-bit mixer](../p1-native12-xorg-tb-20261220/xorg_tb.py).
- skew and reverse have two banks of 768 entries each. The two candidate
  slots are independent functions of the same PC. skew probes stock then
  mixed, reverse probes mixed then stock. Every position up to and including
  a hit counts as a comparison, including holes. The first cold choice wins
  if both are empty, so reversing the order can alter later occupancy.
- On a miss use the first empty choice or the least recently touched
  candidate, using exact event numbers. Each placement or hit updates the
  last touch. Only the occupied bit and PC participate in matching.
  The C simulator caps input at ten million little-endian 64-bit events.

## Limits

The earlier [Xorg supervisor measurement](https://github.com/Garyu-tt/exoboot/commit/38564294cf20cfa89ea93ae2a44b7c94e19aa8b2)
counts real Skrillex lookups across a whole guest including kernel work.
This experiment sees a client process only. Neither its miss rate nor the
percentage improvement can be applied to those physical counters.
A QEMU TB entry gives no proof of completed instructions or the boundaries
Skrillex would select. This model omits byte revalidation, page walks,
budgets, oversized translations, other processes, synchronization, hash
cost and the cost of storing recency. Nothing here changes the live
runtime or measures a speedup.

## Reproduce

Use the same pinned client, libraries, six .deb files, checkout and host
requirements described in the linked xmessage check. Pick an unused
directory. The harness binds the previous suite by SHA-256, preserves
its checks and extends a private copy to feed PC order to the simulator
before the temporary namespace closes. No trace leaves that namespace.
Only counts and digests are retained. The independent Python oracle loads
the two original index functions from a pinned file. Tests exercise
collisions, cold slots, PC zero, 64-bit addresses, malformed input, reuse
and results accounting with UBSan.

~~~sh
sha256sum --quiet -c SHA256SUMS
nice -n 19 taskset -c 2 python3 -IB test_paired.py
nice -n 19 taskset -c 2 python3 -IBO test_paired.py
nice -n 19 taskset -c 2 python3 -IB replay.py "$SKR" "$DEBS" "$LIBS" "$XMESSAGE" "$UNUSED"
~~~

The three observations are in [samples.json](samples.json), SHA-256
`8586cf94c2a4eef7fd68efe750b2a90c239aef891e776bd5d59f913d833378e0`.
New runs can have different mappings, counts and outcomes.
