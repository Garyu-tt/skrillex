# Performance results (G15 programme)

All numbers come from `qemu-aarch64 10.2.1` on a shared, loaded laptop.
**Wall times here are not Switch timings.** Counts (translations, misses,
block ends, code sizes, fetches) are properties of the translator and the guest
workload, and do transfer.

## Workload

Original Ubuntu kernel (bzImage sha256 `fc6f2a37…53be`) and initramfs
(`59db4691…7550`), 1024 MiB, native mode, Native19 CPU flags, `-mcpu=cortex-a57`,
fixed retired-instruction budget. Base commit `fb36311`.
Equivalence check: final `stop=` line and all guest GPRs must be byte-identical.
This compares end states only, not every intermediate state.

## 80,000,000 retired instructions

| build | translations | misses | hit_prefix | hit_full | full fetches | overflow retries | qemu seconds (uncontrolled load) |
|---|---|---|---|---|---|---|---|
| fb36311 | 283,710 | 283,715 | 28,861,615 | 6,668,026 | 16,114,809 | 4,741 | 786 |
| + packed code ring | 70,935 | 70,940 | 29,009,035 | 6,733,381 | 15,967,389 | 0 | 517 |
| + short system fetch + lookahead | 70,906 | 70,911 | 33,890,589 | 1,851,856 | 11,085,835 | 0 | 435 |

All three end with identical registers, RIP and retired count; 35,813,350 native
block executions each. The last two builds also contain the software TLB.
The seconds column was measured under different concurrent load and is not a
speed-up claim; see the controlled timing table.

## Profile at 40,000,000 retired (`-DSKR_X64_PROFILE`, TLB build)

Phase share of the run loop (qemu ticks, includes instrumentation overhead):
fetch+lookup 41.2%, native execution 22.7%, interpreter 11.7%, data staging
3.5%, emit 1.9%, lift 0.8%, the rest is loop overhead.

Why blocks are short (executed native blocks):

| block ends at | executions | instructions per block |
|---|---|---|
| memory instruction (always alone) | 5,862,622 | 1.00 |
| direct branch | 2,571,473 | 5.57 |
| conditional branch | 2,269,174 | 2.86 |
| before a memory instruction | 2,021,614 | 1.82 |
| before an interpreted instruction | 1,201,037 | 2.55 |
| instruction limit | 2,748 | 3.39 |

6,579,941 of 40M instructions are interpreted; RET, CALL, PUSH and POP
register, CALL memory and LEAVE are over 94% of them.

Emitted code: 25,960 blocks, 11,293,052 bytes, 435 bytes on average.
Sizes: ≤64 B 1,732; ≤128 3,397; ≤256 5,993; ≤512 7,674; ≤1K 5,294; ≤2K 1,486;
≤4K 384. A 4 KiB slot per block left about 89% of the code area empty.

Software TLB: 52,069,033 hits, 4,733,217 misses (91.7% hits). `gprof` on the
unmodified build (8M) put about 45% of non-startup samples in page walks and
region lookups.

## Ring wrap stress

40M retired with a 512 KiB ring and 5120 entries
(`-DSKR_X64_PACKED_RING_TEST_BYTES=524288`): registers identical to fb36311,
25,117 translations, 4,072 hot-block promotions.

## Wall time, alternating A/B, 40,000,000 retired (qemu, shared laptop)

| pair | 1-minute load | fb36311 | new build | ratio |
|---|---|---|---|---|
| packed + lookahead | 2–4 | 97.9 s | 67.8 s | 1.44 |
| packed + lookahead | 2–3 | 101.6 s | 67.8 s | 1.50 |
| default flags (TLB + short fetch) | 6–8 | 245.5 s | 182.1 s | 1.35 |
| default flags (TLB + short fetch) | 4–8 | 203.1 s | 175.4 s | 1.16 |

Background load varied, so treat the ratios as rough. All runs end with identical
registers. None of this is a Switch measurement, and the gain from fewer
translations grows with run length, which 40M does not show.

## Tests on the final tree

Full host and AArch64 `check` / `check-aarch64` pass (see HANDOFF for the two
pre-existing quirks and how they were worked around), the freestanding
fixed-cache suite passes with the default geometry and with the packed ring
(128 entries, with lookahead), and `check_x64_memory_lookahead.py` passes. The
full suite ran once, on the final tree, not after every commit.
