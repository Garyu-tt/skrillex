# Real Ubuntu Pixman code through Skrillex's dense AArch64 cache

For 192 calls to two unchanged AMD64 Pixman functions, the optional
memory lookahead reduced the warm two-way cache's requested executable
spans from 1,921,705 to 1,341,580 bytes, **30.19%**. All 8,320 cache
lookups were hits in either case. Four ways left both counts unchanged
when each function received its exact instruction budget. A separate
stress case with deliberately short slices produced a different result.
These are requested lengths from the RAM span wrapper. No throughput,
physical memory traffic or target speedup is inferred.

## Input and semantic checks

The original 710,832-byte Ubuntu `libpixman-1.so.0` has SHA-256
`73aa0daeedb7228754d798b194e2ff69c8b82a689b9aa4f1d8ab32a8763b0cc5`.
It belongs to the 56-file offline Xorg dependency set with ordered
SHA-256 inventory digest `52b7af472a07f1c1f4aa1982fb1bc2410c1dd9867876d07bb86e6277bcb4696e`.
The original executable ELF page at offset 0x63000 contains both exports.
`pixman_region32_contains_point` is at 0x63760 (278 bytes) and
`pixman_region32_contains_rectangle` at 0x63430 (454 bytes).
No ELF or extracted page is included in this report.

The AMD64 oracle calls both functions in the pinned shared library.
Synthetic valid regions are empty, a single rectangle or 72 disjoint
boxes arranged in bands with gaps. Half-open coordinate comparisons
and independently summed intersection areas check the return and the
permitted output bytes. The cases include negative coordinates, edges
and holes. Point calls returned 40 hits and 56 misses. Rectangle calls
returned 46 outside, 18 inside and 32 partial intersections. These inputs
exercise clipping code. They are not a trace of a graphical session.

The AArch64 fixture maps the original page unchanged at guest 0x50000000.
Data and stack use separate non-executable pages and the next executable
page is absent. The harness supplies SysV arguments and a return address
just outside the allowed code range. An independent calibration with
4096 instructions available verifies that each return reaches the sentinel
and records its retirement count. This out-of-range stop belongs only to
the fixture. Each measured slice must stop at exactly the requested
budget and return to the same eventual RIP as calibration.

At every measured boundary the actual generated AArch64 code under
QEMU Cortex-A57 agrees with the Skrillex USIR reference for GPRs, XMM
state, flags and their defined mask, RIP, interrupt shadow, TSC, selected
control registers, execution status, retirement, fault fields, page tables,
code and both data pages. The final stack and CPU results also match
the unsplit calibration. The native AMD64 oracle checks the externally
visible return and output, without assuming that caller-saved registers
match across ABIs. The original guest code, source files, page checks,
A-bit handling, cache policy, synchronization and executable validation
are unchanged. The hosted fixed-cache test profile enables XMM tracking
and diagnostics. It omits the full Linux runtime and SoftFloat profile.

## Results

All passes execute 19,567 guest instructions. Each budget policy begins
with a new session and repeats precisely once. The first pass mixes cold
and repeated accesses. The warm pass starts with the preceding state.
Both profiles have 1,536 slots. A small slice cycles through 1, 3, 7,
17, 31, 11, 2 and 13 instructions, starting at the case index modulo
eight and clipping the last slice to the exact remaining count. The
warm split cases use 1,997 slices and 9,357 lookups.

| Warm pass | Ways | Lookahead | Misses | Budget / PC mismatch | Full hits | Requested executable bytes |
|---|---:|:---:|---:|---:|---:|---:|
| Exact | 2 or 4 | off | 0 | 0 / 0 | 912 | 1,921,705 |
| Exact | 2 or 4 | on | 0 | 0 / 0 | 284 | 1,341,580 |
| Small | 2 | off | 1,183 | 1,183 / 0 | 692 | 2,840,874 |
| Small | 2 | on | 1,183 | 1,183 / 0 | 255 | 2,434,623 |
| Small | 4 | off | 337 | 171 / 166 | 816 | 2,154,185 |
| Small | 4 | on | 337 | 171 / 166 | 255 | 1,633,095 |

On the short-slice workload the four-way layout retained more usable
translations for different instruction limits. Its 384 sets can also put
more PCs together than 768 two-way sets. The recorded mismatch describes
the selected replacement slot. It does not identify a unique cause of
eviction. Total syncs including calibration fell from 2,736 to 1,088 in
that mixed experiment. Changing lookahead alone did not affect emission
or sync counts. The first exact pass required 90 emissions at either
associativity. No overflow retry, failed lift or failed emission occurred.

## Full fetches outside cache lookup

The decoder wrapper returns exactly the original result. It also checks
a 15-byte decode of the same freshly fetched bytes without using the
shorter result for execution. Every pass included 384 register PUSH, 384
register POP, 192 near RET and 80 XMM memory operations handled outside
the JIT cache. Those 1,040 operations account for 998,400 requested bytes
in 960-byte full views. The warm exact two-way lookahead run made 1,324
full fetches, consisting of those 1,040 plus 284 full hits. All observed
system decode fields matched the 15-byte probes. No conclusion follows
for other instructions, page boundaries, permission failures, changing
bytes or aliases of page tables. This probe cannot justify omitting a
full fetch, retry or validation in production.

## Implication for G04

The published G04 `compare.json` has SHA-256
`0c90410d1e6dfa415d0710c4c7e0f4567695149ad66f0fe173c3331670274e99`.
The physical run recorded 145,502 budget misses among 923,091,624 misses
(0.0158%). Its 913,500,682 PC mismatches dominate. The short-slice stress
case does not support a default change to four ways. G04 also recorded
1,019,427,822 more full fetches than full hits plus misses. No continuous
PC sequence or breakdown of system opcodes can be recovered from those
totals. The Pixman percentages cannot be extrapolated to that workload.

Keep two ways for compatibility testing. For a separate optimization
trial, measure the existing opt-in memory lookahead with actual
executable-span totals, eligible memory-boundary hits, system-decode
classes, retired instructions and identical output checks. Keep
permission checks, A-bit refetch, synchronization and all restart
conditions. Measure elapsed time separately on comparable inputs.

## Reproduction

Use an AMD64 Linux host with Python 3, AArch64 GCC and qemu-aarch64
already installed. Set SKR to the source root at
`5cb0883777e67d136f34a49ddf9641c0df5a9669` and PIXMAN to the sealed
library file. The driver checks the ordered SHA-256 inventory of 72
selected C files, fixtures and headers. It uses one logical CPU,
nice 19, 1 GiB address-space and 80 CPU seconds per process, with a
100-second wall limit per command. The compiler runs serially. Original
code bytes travel to QEMU via stdin. The driver builds in a temporary
directory here and prints only counts and hashes. The toolchain versions
and QEMU digest in the report reflect this run.

```sh
export PIXMAN
python3 -B run.py "$SKR" "$PIXMAN" | cmp - result.json
python3 -B -m unittest -v test_next06
```

Without PIXMAN, the library test skips. The remaining tests check
geometry, source and report seals, malformed rows, altered counters
and the consistency of all four profiles.
