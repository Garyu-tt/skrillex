# Static placement on the original G02 AMD64 binaries

The current two-way index placed more candidate addresses than either
alternative two-way hash on each of the four binaries, averaged over
four load biases. Increasing associativity reduced overflow in these
static windows. Dynamic hit rates, emission counts and time on Tegra
remain unmeasured for the alternatives.

## What was measured

The probe verifies the hashes of Xorg, modesetting and glamor exported
from the guest disk, plus the unchanged G02 cpio and its musl ELF.
Musl's executable PT_LOAD maps file offset `0x1daa0` to the same virtual
offset. The 15-byte fingerprint there matches the recorded G02 MOVD
failure at `0x7ec46d754aa0`, consistent with a load bias of
`0x7ec46d737000`. The probe disassembles .text using GNU objdump 2.46.
It never invokes a guest binary.

Candidate starts include the section start, decoded symbols and ENDBR64,
direct branch and call targets, conditional fall-through and call return
addresses. Targets must match a decoded instruction in .text. This
heuristic omits unknown indirect targets and additional translation
boundaries such as memory operations and instruction budgets. It can
include cold or unreachable code.

For each ELF, sort unique candidate addresses and take disjoint windows
of 1,024. Drop the incomplete final window. Test each window at biases
`0`, `0x555555554000`, `0x7f0040000000` and `0x7ec46d737000`.
These are sensitivity controls. Only the last bias on musl has the G02
fingerprint attribution. No Xorg process address was inferred.

All variants have 1,536 slots. A W-way table has 1,536/W sets. For each
set, count the distinct tags beyond W and sum across sets. The table
shows the mean percentage of addresses that cannot fit simultaneously,
with equal weight per window and bias. The last two columns instead
give the unplaced share for two separate 768-slot banks. Each address
has one original-index slot in the first bank and one Fold10 slot in
the second. First-fit tries them in that order, in increasing PC order,
without eviction. The optimum permits unrestricted rearrangement.

| ELF | Starts | Windows per bias | Original 2 | Mixed 2 | Fold10 2 | Original 4 | Original 8 | Skew first-fit | Skew optimum |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Xorg | 102,819 | 100 | 14.03% | 15.87% | 14.57% | 6.50% | 2.35% | 9.92% | 1.28% |
| modesetting_drv.so | 3,517 | 3 | 13.35% | 16.29% | 14.96% | 6.56% | 2.34% | 9.86% | 1.42% |
| libglamoregl.so | 6,637 | 6 | 14.32% | 15.99% | 14.98% | 6.82% | 2.64% | 10.05% | 1.46% |
| ld-musl-x86_64.so.1 | 22,948 | 22 | 13.97% | 15.85% | 14.52% | 6.62% | 2.31% | 9.95% | 1.33% |

For the skew optimum, each PC is an edge between its two possible
slots. A connected component can place as many tags as the smaller
of its edge and vertex counts. Orient a spanning tree away from one
root, then assign one additional edge to the root by choosing it at
an endpoint of that edge. Exhaustive small-graph tests check this bound.
Real placement has scheduling and movement costs. Relocating machine
code could require extra cache maintenance and publication checks.
The synthetic 4 KiB fixed-offset control also leaves 488 of 1,024 tags
unplaced even under optimal skew placement.

The static results favor measuring four-way lookup with the original
index next. A candidate would need to preserve the same set selection
in both prefix and full lookup, validate guest bytes and permissions,
and record metadata probes, replacements, overflow, syncs and elapsed
CPU time. No production policy or runtime was changed here.

## Reproduce in WSL

Use the directory containing the pinned cpio and the
`original-xorg-attribution-01` exports. The report stores aggregate
counts, input hashes and a digest of sorted little-endian 64-bit starts
for each ELF. It retains no guest binary or disassembly.

```sh
export G02_DIR="$P0/p1-g02-prep-2645-01"
export G02_LOG="$G02_DIR/g02-closed-http-evidence-20261219/runner.log"
nice -n 10 python3 -B static_elf_probe.py "$G02_DIR" | cmp - static_report.json
nice -n 10 python3 -B -m unittest -v test_cache_probe test_static_elf_probe
```

The exact report comparison includes the GNU objdump version string.
The pinned ELF test skips when G02_DIR is unset. Earlier physical and
synthetic results are preserved separately in `report.json`.
