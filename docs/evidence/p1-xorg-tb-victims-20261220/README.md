# Eight shared victim slots on Xorg help

Across three new QEMU traces, eight shared victim slots saved **1,857 net misses**
against two-way Mixed, at **122,535 extra tag checks**. Four-way Mixed still
had 1,548 fewer misses than the victim design and needed 1,784,053 more tag
checks. This is a tradeoff in a PC-only model. No native timing was measured.

## Matched outcomes

All policies received the same 713,078 TB starts in each column, including
loader activity. Each trial had 4,113 distinct PCs. The three PC and tag-order
digests differ from one another and the six earlier trials. ASLR stayed enabled.
Before these runs, Mixed had the fewest summed two-way misses across the
[initial three trials](../p1-native12-xorg-tb-20261220/README.md) and
[three paired trials](../p1-xorg-tb-paired-20261220/README.md). Totals
were 35,140 Mixed, 36,773 stock, 38,281 Page XOR and 45,335 Fold10.
This choice used no new outcomes. All caches start empty.

| Policy | Misses 1 | Misses 2 | Misses 3 | Total misses | Total tag checks |
|---|---:|---:|---:|---:|---:|
| Stock two ways | 6,777 | 5,827 | 5,711 | 18,315 | 3,108,857 |
| Mixed two ways | 5,517 | 5,688 | 5,784 | 16,989 | 2,989,281 |
| Mixed with eight slots idle | 5,531 | 5,701 | 5,888 | 17,120 | 2,981,635 |
| Mixed with eight shared victims | 4,769 | 5,091 | 5,272 | 15,132 | 3,111,816 |
| Mixed retaining LRU on replacement | 6,477 | 6,443 | 7,383 | 20,303 | 2,979,745 |
| Stock four ways | 4,721 | 4,453 | 4,560 | 13,734 | 5,038,707 |
| Mixed four ways | 4,565 | 4,579 | 4,440 | 13,584 | 4,895,869 |

Relative to full two-way Mixed, the victim design converted 757, 607 and
589 misses into hits and lost 9, 10 and 77 prior hits. It cut total misses
by 10.93%, or 0.087 percentage points of TB starts. It performed 4.10%
more tag checks. The eight idle positions isolate the cost of carving out
space. They cost 131 net misses. Sharing them recovered 1,988 hits with
17,120 side lookups, 130,181 side tag checks and 10,629 demotions on
complete misses. The cheaper replacement rule kept the old most-recent
entry on every full miss, leaving the new line first for eviction until
a successful touch. It lost 4,349 hits and saved 1,035 misses against
ordinary Mixed. These three inputs give no reason to adopt that rule.

## Fixed capacity and search cost

The ordinary models use 768 sets of two or 384 sets of four, with the
source's ordered way search, first vacancy and exact LRU. The side design
keeps Mixed modulo 768 unchanged. It removes the second way from rows
95, 191, …, 767, leaving 760 pairs and eight singletons. The eight
released slots form one shared fully associative area. After a primary
miss, scan that area in slot order. On a hit exchange the matched slot
with the selected primary slot and update primary recency. On a complete
miss with a full primary set, demote its LRU into the first shared vacancy
or a round-robin victim and advance the cursor. A side hit leaves the
cursor unchanged. Only the idle control sets aside space without using it.

One check means visiting a logical tag position, including an empty one.
Each access makes a single ordered search. Additional vacancy selection,
index arithmetic, recency maintenance, indirection, prefix and full-fetch
passes, byte comparisons, execution, synchronization and emission are
outside this counter. Against Mixed two ways there were 66 additional
checks per net miss saved. Against four ways a further net miss avoided
cost about 1,152 additional checks. Neither ratio estimates time.

One possible representation exchanges 16-bit physical slot IDs and keeps
each emitted block and its metadata at their original offsets. A full
1,536-ID map plus one cursor byte would add 3,073 bytes to the
[published dense layout](../p1-cache-density-20261219/HANDOFF.md),
bringing it to 8,044,289 bytes before any further padding in the same
8 MiB mapping. The 1,536 executable slots and uncached 64 KiB overflow
area stay fixed. A real implementation would pay for slot-ID loads on
the hot path, initialize the entire map under the arena lease and guard
against aliases. This study implements only the model.

## Invalidation and limits

A second pass inserts ten synthetic whole-cache resets per trial,
immediately before TB indices 65,536, 131,072, … (zero-based). The
victim design now saves 1,826 misses against Mixed two ways at 203,509
extra checks, about 111 per net miss saved. It has 1,164 more misses
than Mixed four ways. This stress case does not reconstruct guest
invalidations. A PC can name different executable bytes and contexts.
Every real lookup, including a side hit, needs fresh permission and
byte validation, compatible execution state and budget, a valid owner
and the existing PE and instruction-cache synchronization. Reset and
invalidation must cover both tiers. An overflow or failed publication
cannot produce a reusable translation. The QEMU streams supply none of
these events. The trace model assumes successful publication on every
miss and a valid hit on an equal PC. Its misses cannot be equated to
actual Skrillex retranslations. TB boundaries differ across engines.
The earlier preflight and synchronization experiments do not establish
a conversion from these counts to elapsed time. No default change follows.

## Reproduction

Use Python 3.9+ on Linux with LF source files. The paired recorder and
its imports are verified by SHA-256. From a separate directory set
SKR_EVIDENCE to the local Skrillex docs/evidence directory. The tests
use synthetic inputs and the retained result. An independent simulator
uses physical slot IDs and timestamps for 4,096 randomized operations,
including invalidations and failed publications. Two- and four-way
baselines are also checked against the earlier recorder.

~~~sh
python3 -B -m unittest -v test_victim
python3 -B -O -m unittest -q test_victim
sha256sum result.json
~~~

For a fresh experiment, XORG and LIBS must point to the exact original
ELF and the sealed directory of 56 libraries. The unchanged recorder
uses one loader-only dependency check and three traced invocations with
Bubblewrap network isolation, read-only inputs, private scratch, one
logical CPU at nice 19, 8 CPU seconds and 12 wall seconds per invocation,
1 GiB address-space limit and 64 MiB file limit. Each exits zero with
empty application stdout and the expected 6,666-byte stderr for help.
The loader-only check verifies 33 linked objects separately. No untraced
help invocation is added. Only digests and aggregates survive.

~~~sh
timeout -k 4s 105s python3 -IB victim.py "$XORG" "$LIBS" > fresh.json
~~~

The retained result.json SHA-256 is
80624aae740327e2b149ceaaa08334ce0487d050e9fcf5f3b741e81a1b81e407.
