# Bounded REP MOVS page copying

Base: local `ac1dd1c592bb4586727509f2f79e8b28d7e1bdc7`, tree
`957c402c2a6c078a231cbe098126615c3d65257e`, equivalent to published
`e54aca180464a89d424a7fbc60101d88360feb44`. Work is isolated from physical
S34/native06 and from the separate cache-observer/density candidates.

## Implementation

Extend the existing conservative STOS page window to REP MOVSB/W/D/Q. Each
operand must fit in one base page and one contiguous RAM mapping. The count
also respects RCX and the remaining 1,024 unfinished-element quantum. FS/GS
and DF use the same effective addresses and register updates as the original
element path. No address-size or instruction-encoding support is added.

Copying requires disjoint **host backing ranges**. Guest virtual or physical
addresses alone cannot establish that property. All overlaps, including
distinct physical mappings onto the same host bytes, keep the original
element order. The optimized copy therefore uses memcpy only for disjoint
ranges. Both source and destination must already have their required A/D
bits: a first update runs through the original read-before-write path.

Before copying, the destination is checked against the executing instruction
and every full eight-byte entry in the code, source and destination page
walks. A copy cannot modify a future element's decode or translation within
the window. Base-page boundaries are retained even for large guest pages.
Failed speculative checks produce no data, A/D updates or fault report;
the original element path determines the actual first fault and partial
progress. No staged pointer survives a runner-loop iteration.

IF=1, interrupt routing, diagnostic progress callbacks, MMIO, split operands,
noncanonical addresses and noncontiguous RAM keep the element path. State,
retirement, the shared unfinished-element quantum and subsequent cache
invalidation are unchanged. Source-stage allocation is confined to the copy
branch; ordinary STOS does not initialize an unused source stage.

## Verification

The new regression was first run against the original `x64_run.c`, before
the implementation. The original and final optimized versions have the same
architectural digest `ab80888ce08fb07c`: **1,082 guest checkpoints and 804
real AMD64 REP instruction oracle cases**. Coverage includes all widths,
both directions, FS/GS, unaligned and cross-page data, zero/short counts,
multiple quantum yields, and a quantum shared by two REP instructions.

Fault controls cover source-before-destination priority, repeated unchanged
faults followed by repair, split-element rollback, RAM-region ends, MMIO
without callbacks, write protection, undefined DF and zero execution budget.
Coherence controls overwrite the executing instruction and each paging level,
all three leaf dependencies, and code NX. They include source data aliasing
pending source A-bit and destination A/D updates. Overlap cases compare the
actual native REP result, including element-width partial overlaps and
different-GPA mappings onto identical host backing.

The existing STOS regression retains its **286 checkpoints / 204 native cases**
and digest `26da12a66b80d914`. The system stack/string suite also passes.
ASan/UBSan passes the complete MOVS digest; leak detection is disabled.

Three deliberately broken first-candidate variants fail the new controls:
omitting the source-table dependency check changes restart state; omitting
the source A-bit guard copies stale data; omitting host-overlap rejection
disagrees with native REP. The subsequent source-stage lifetime optimization
does not change these guards and repeats the final complete digest and
sanitizer controls. Raw logs and source seals are in `evidence/`.

An initial added A-bit fixture assertion omitted an already-preset dirty bit;
it failed equally on the original scalar source and was corrected before
the final baseline comparison. Its failure log remains in the full local
journal `/workspace/scratch/643a1bdca0ea/movs-logs/`.

## Reproduce and qualify on ARM

```sh
make build/x64-movs-page build/x64-stos-page
build/x64-movs-page ab80888ce08fb07c
build/x64-stos-page
make build/aarch64/x64-movs-page
qemu-aarch64 build/aarch64/x64-movs-page ab80888ce08fb07c
```

The AArch64 test runs both reference and generated-native modes and requires
equal architectural digests. It uses the same test source, with a scalar
expected-data implementation where the native x86 oracle is unavailable.
Its two expected markers each contain `checkpoints=1082 native=0` and
`digest=ab80888ce08fb07c PASS`. The integrated experimental CPU profile must
use the same defines and numerical libraries as its runtime. ARM qualification
and a later full runtime build are owned by the coordinator; they are not
claimed by these hosted results. No Switch/USB action was performed here.

## Performance scope

The existing calibrated benchmark checks full output bytes and final
registers before reporting three timing samples. It repeatedly copies a
cached 4 KiB page with IF=0 and no callbacks. Original paired samples measure
MOVSB **3.69–3.78 MiB/s** and MOVSQ **29.20–30.22 MiB/s**. The final candidate
measures **1,730.36 MiB/s** and **6,372.05 MiB/s**, respectively. This is the
removal of per-element decode/page-walk work, not DRAM bandwidth or a measured
Linux boot speedup. Actual boot frequency and eligible IF state remain to
be profiled on the target.

The first generic helper also initialized a source stage for STOS. The paired
benchmark exposed its overhead; confining that stage to MOVS improved the
final STOSB/Q samples to **2,030.12 / 6,739.30 MiB/s**, near the original
**2,089.54–2,103.05 / 7,023.47–7,254.14 MiB/s** samples. These shared-host
microbenchmarks still show variation and do not prove zero STOS overhead.
All raw paired and final samples are retained; no target-speed claim is made.
