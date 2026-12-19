# G02 dense-cache measurements and candidate geometries

The original G02 runner used Native10. The fixed-cache index in
`source/x64_native_fixed_cache.h` is shared with Native11 at
`eb8e343d44fd297e2dee77eefabb5450288d1913`. This offline follow-up to
`deb6b286a77fda87bdb59e627852101f438d8d2d` leaves the runner, guest and
physical G03 untouched. No new physical timing or speedup is claimed.

## Physical G02 counters

The probe checks the SHA-256 of the closed `runner.log`, all 710 paired
runtime/cache snapshots, counter partitions, monotonic increments and
the final synchronization count. Four consecutive windows of roughly
710 million guest instructions show why comparisons need matching phases.

| Retired through | Instructions/s | Fixed lookup misses | Emitter calls/s | Overflow retries |
|---:|---:|---:|---:|---:|
| 708,961,574 | 889,417 | 17.02% | 72,069 | 118,439 |
| 1,421,883,695 | 601,149 | 33.62% | 93,684 | 743,210 |
| 2,130,895,917 | 706,981 | 29.69% | 82,158 | 667,454 |
| 2,841,849,721 | 518,822 | 44.74% | 106,088 | 1,202,542 |

These correlations do not isolate CPU, rendering or device costs.
The `miss_pc` counter describes the selected victim. A different PC in
that slot cannot distinguish compulsory, capacity and conflict misses.

The arena adapter in `tests/x64_native_fixed_cache_arena.c` reports the
last code size every 10,000 synchronizations. All 39,358 samples are
present. The lower median was 264 bytes and the largest sample was 8,832.
Only 14 samples were in (3,072, 4,096], 255 in (4,096, 8,192] and 19
above 8,192. This periodic sample is biased toward re-emissions and can
alias loops. Frequently reused resident code may never appear in it.
The full counters give 393,586,258 successful emissions, the same count
of sync requests and 2,731,645 overflow retries. One retry adds a second
emitter call per overflow, while only the completed emission is synchronized.

The following byte budgets include 1,096 bytes per entry, one victim byte
per pair, and the original 65,536-byte uncached fallback in 8 MiB.

| Two-way layout | Total bytes | Spare bytes |
|---|---:|---:|
| Existing 1,536 × 4,096 | 8,041,216 | 347,392 |
| 1,984 × 3,072 | 8,335,840 | 52,768 |
| 1,920 × 3,072 plus 32 × 8,192 | 8,366,288 | 22,320 |

The last two rows are arithmetic feasibility checks only. The split design
would require dual lookup or routing, shape-aware replacement and fresh
layout validation. A smaller slot can turn a hot resident block into
uncached overflow. Preserve the 64 KiB admission ceiling. The 8,832-byte
sample alone rules out treating 8,192 as a safe cap.

## PC-only model

The original and mixed indices reproduce all 30 earlier warm-miss totals.
The additional `fold10` applies unsigned right-shift XORs by 40, 20 and
10 bits before reduction. All models use exact LRU and immutable PC tags.
Warm miss rates below cover passes 2 through 8. They exclude code size,
page checks, budgets, byte changes, metadata probe costs and CPU timing.

| Repeated sequence | Original 2-way | Mixed 2-way | Fold10 2-way | Original 4-way | Original 8-way |
|---|---:|---:|---:|---:|---:|
| 16-byte stride | 75% | 38.48% | 0% | 0% | 0% |
| Same offset in 4 KiB pages | 100% | 39.36% | 0% | 100% | 100% |
| Varied offsets in 4 KiB pages | 45.51% | 34.18% | 16.02% | 29.49% | 15.33% |
| 4 GiB alias | 100% | 36.91% | 0% | 100% | 0% |
| 2 MiB stride | 100% | 36.62% | 0% | 100% | 100% |
| 3,072 PCs | 91.67% | 90.30% | 100% | 100% | 100% |
| Synthetic repeats of G02 progress RIPs | 12.13% | 12.41% | 13.26% | 1.55% | 0% |

G02 has only 709 progress RIPs, 582 distinct, spaced roughly four million
instructions apart. The final row deliberately repeats those sparse
addresses. They capture slice boundaries and may include HLT or system
paths. They cannot reconstruct a sequence of cache lookups. Fold10 loses
to the current two-way index on this corpus. Its same-offset 4 KiB result
also changes from 0% to 100% when using 1,984 slots. The modulus matters.
Keep the current policy pending contiguous lookup traces with full-key,
code-size and overflow outcomes in a separate diagnostic build. Compare
identical instruction windows, architectural state and actual AArch64 cost.

## Validation and restart boundaries

* Of 1,216,254,442 full fetches, 551,529,187 precede no fixed-cache
  decision, by subtracting full hits and misses. These include system
  opcodes and early exits in `source/x64_run.c`. Distinguish those paths
  before tuning validation. A system-only bounded decode needs fallback
  for incomplete or ambiguous bytes, exact permission faults, A-bit updates
  and alias refetch. Keep fresh executable checks on every cached path.
* `source/x64_run.c` clears the chosen entry before emission.
  `source/aarch64_emit.c` rejects insufficient capacity before writing.
  Investigate retaining the previous slot **only** after a proven no-write
  refusal and disjoint overflow execution. Cover failed publication and
  stale aliases as well as a large block alternating with two small hot
  blocks. Preserve the lease, PE checks, full sync for new code and
  context synchronization on hits in `source/native_code.c`.
* Native11 still constructs CPU, bus, replay clock and session locally in
  `tools/linux/replay_system.c`. `ReplayExecution` has no restore input.
  An initial diagnostic checkpoint would need a quiescent slice boundary,
  versioned CPU and RAM, virtual time and interrupt state, immutable base
  plus consistent disk generation, UART and VirtIO state. Normal queue
  initialization zeros the used header in `source/virtio_split.c`.
  Restore needs a separate rebind path preserving queue cursors and RAM.
  Reject active GPU resources or contexts until renderer state is
  serializable. Rebuild translations and host bindings on restore.
  See `docs/evidence/p1-checkpoint-feasibility-20261218/HANDOFF.md`.

## Reproduce

Run in this directory with Python 3. The physical input is the local
`p1-g02-prep-2645-01/g02-closed-http-evidence-20261219/runner.log` under p0.
Only aggregated measurements and modeled results are retained here.

```sh
export G02_LOG="$P0/p1-g02-prep-2645-01/g02-closed-http-evidence-20261219/runner.log"
python3 -B -m unittest -v test_cache_probe
python3 -B cache_probe.py "$G02_LOG" | cmp - report.json
```

With `G02_LOG` unset the physical test skips. Running `cache_probe.py`
without a path reproduces the independent synthetic and layout sections.
