# Checked page-table entry load

Branch `perf/x86-page-table-load-20261218`, based on `202587a4f64d4877f4130fce7e9eeb57e80f3e6d`.

## Change and contract

`read_table_entry` still calls `skr_machine_ram_span` for exactly eight readable
RAM bytes and returns the original error before touching them. Only the
successful little-endian value construction changes: an exact-size `memcpy`
into byte storage followed by fixed shifts replaces a variable shift loop.
This remains portable across host byte orders, permits unaligned host backing,
and introduces no typed-pointer alias assumption. MMIO callbacks, permissions,
span checks, page-walk ordering, reserved-bit checks and staged A/D behavior
are unchanged. No translation cache or CPU feature changes belong here.

On the inspected GCC 14.2 x86-64 build, the old eight-iteration
`movzbl / shl / or / cmp / jne` loop becomes one 64-bit load, after the same
successful RAM-span branch. Whole `walk_pages` size changes from 1255 to 1268
bytes due to register allocation/layout; this is not a code-size claim.

## Bounded validation

Existing `x64-mmu` and `x64-system-mmu-controls` regressions pass. These cover
page sizes, permissions/faults, RAM-only table backing, CR0/CR4 controls and
staged accessed/dirty behavior, rather than mirroring the new expression.

`tools/bench_x64_mmu_walk.c` exercises actual `skr_x64_mmu_probe` and
`skr_x64_mmu_stage_ad` calls with deliberately unaligned host backing, changing
leaf addresses, execute/write accesses and result checks. Build both original
and candidate with identical `cc -O2 -std=c11 -UNDEBUG -Iinclude -Isource`, the
benchmark source, `source/machine.c` and the selected `x64_mmu.c`. The original
source can be obtained from the base commit above. Run with argument `1000000`.

Five alternating before/after runs were pinned to available host CPU 8 after
a 20,000-iteration warmup. Medians in nanoseconds per real walk:

| Workload | Before | After | Time reduction |
|---|---:|---:|---:|
| 4 KiB probe | 40.963 | 28.366 | 30.75% |
| 4 KiB stage/apply A/D, already set | 59.536 | 47.290 | 20.57% |
| 2 MiB probe | 32.513 | 23.375 | 28.11% |
| 1 GiB probe | 23.998 | 18.418 | 23.25% |

## Freestanding follow-up

The repository also builds with `-ffreestanding -fno-builtin`. A plain
`memcpy` produces an out-of-line call in that profile, so GCC/Clang explicitly
use `__builtin_memcpy` for this fixed copy; other compilers retain standard
`memcpy`. The default hosted benchmark binary is byte-identical after this
change. With the freestanding flags, the copy call is absent and three paired
runs retain the improvement: 4 KiB probe 39.208 → 27.316 ns, staged A/D
56.939 → 46.621 ns, 2 MiB 31.068 → 22.885 ns, 1 GiB 23.220 → 17.867 ns.
Checksums match, and the existing MMU regression also passes with those flags.
`freestanding-summary.json` records this separate compiler-profile check.

Checksums match for every before/after workload. `benchmark-summary.json`
retains medians, observed ranges and compiler identity; the shared host had
one stage-A/D outlier, so no whole-guest speedup is inferred. This is not an
AArch64, Switch, Linux boot or KDE performance measurement.

Full commands, ten small benchmark logs, old/new disassembly and regression
logs are retained at `/workspace/scratch/2c4a84bc3181/mmu-read-bench-20261218`.
The ongoing hosted ac46 probe and physical S32 use their frozen binaries and
were not modified. Coordinate cherry-pick with the separate REP STOS lane:
that lane appends a table-alias helper after `apply_ad`; it does not change
`read_table_entry` or this benchmark.

## Replay STOS eligibility audit

Read-only review of the integrated tree through `5717d38` confirms that the
conservative REP STOS page batch can apply to the real replay/LD16 frontend.
`tools/linux/replay_system.c` constructs `SkrX64SystemConfig` without either
`route_interrupts` or `progress_observer`; both fields are zero, including
when progress support is compiled. Its `ReplayConfig.progress` callback runs
between slices and is a different interface. `tools/exoboot/linux_direct16_session.c`
uses `replay_execute`, as does the full native `aarch64/linux_direct16` target
in the preserved integrated-runtime builder. This is eligibility evidence,
not an observed batch count or a physical boot-speed measurement.

The generic `source/linux_direct_platform.c` frontend is different: under
`SKR_LINUX_DIRECT_PROGRESS` it always installs `observe_runner`, even when
the external observer is null. The current batch correctly declines that
configuration. The wrapper is inert when its external observer is null,
so installing it conditionally would be a small possible future change.
No frontend or callback change was made during this audit.

Keep the current IF-clear, null-router and null-observer gates. A router may
mutate device state before every interrupt poll even with IF clear. Supporting
a real observer would additionally require limiting batches before each due
logical-loop callback and advancing loop accounting by the number of completed
elements, while preserving the 1024 unfinished-element yield. A completed REP
retires one instruction; its final element is not an unfinished element.
The current conservative gates avoid changing these callback boundaries.

The running hosted `ac46e6b` probe and physical S32 retain their earlier frozen
binaries; neither includes this performance candidate, and neither was restarted
to investigate its applicability.
