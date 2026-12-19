# MMX memory / LOCK continuation, 18 December 2026

Base: `3f92928019eb4d4ed27715d6851266bdfe605cdb`, following
`a7bf198` and the qualified MMX-shift integration `2e8ac8a`.
Own branch: `fix/mmx-memory-prefixes-20261218`.

The original uncommitted addressing draft remains untouched at
`/workspace/scratch/2c4a84bc3181/skrillex-mmx-memory-addressing`.
Its binary patch/source hashes are preserved in
`/workspace/scratch/bbd0941aa1fa/mmx-recovery/preexisting-addressing.patch`
and `preexisting.sha256`. This continuation combines its intended address
semantics with the completed LOCK lane without copying its broad wrap fault.

Implemented: defined memory 67 and segment overrides, either legacy order
before one REX; LOCK in each newly admitted prefix position; address32
wrap/zero extension before FS/GS; preserved RIP/EIP instruction end; genuine
noncanonical full-span #GP/#SS with unchanged operand and FPU state. Existing
reserved register-only prefix refusals and all CPUID bits remain unchanged.

Focused checks passed: 10,383 guest controls, 840 real AMD fault probes,
48 real AMD address32/SIB/GS probes, 836 previous native LOCK and 5,921 guest
LOCK cases, ordinary-profile refusals, full existing SSE fixture, and UBSan
for the new memory test. Default x64_lift/x64_run objects are separately
compared with the unmodified LOCK base. Full logs and native review probes
are under `/workspace/scratch/bbd0941aa1fa/mmx-recovery/logs/`.

The expanded native probe exposed a draft defect: an operand beginning at
UINT64_MAX-1 can wrap into low canonical space. Real AMD gives #PF on its
inaccessible high page, not blanket #GP. This patch retains the prepared
memory layer's explicit range refusal for such 64-bit wrap; it does not
mislabel it as a noncanonical architectural exception. Low-canonical to
noncanonical-hole crossings do raise #GP/#SS and are covered separately.

Remaining before CPUID.MMX promotion: architectural #AC (RFLAGS.AC is still
globally excluded), the explicit 64-bit operand-wrap boundary, and final
combined FPU/state qualification. Repeated prefix groups and reserved
register-only address/segment/F2/F3 forms are not newly admitted. ARM and
physical Switch acceptance belong to the coordinator's integrated freeze.
