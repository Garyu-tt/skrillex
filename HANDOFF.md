# x87 arithmetic lane handoff

## Recovery checkpoint — 2026-12-18

This worktree was recovered at base `70cb596` on branch
`feat/x87-arithmetic-compare-20261218`. Existing uncommitted changes to the
x64 decoder/dispatcher, optional build target, and x87 arithmetic regression
were preserved in a WIP commit before further work. Their correctness had not
been established in this continuation; this checkpoint is preservation, not
qualification. No CPU capability flag is being promoted.

Scope: guest x87 arithmetic and comparison via the existing ext80 numerical
backend. Root integration and physical Switch operations belong to the parent
agent; this lane does not publish or operate equipment.

Next: inspect inherited changes, build/run a bounded meaningful regression,
correct failures, record final results and remaining x87 contract gaps here.
Full working logs remain outside tracked source in the lane's scratch logs.

## Arithmetic/comparison checkpoint

Recovered implementation now executes register and m16/m32 integer/m32/m64
real FADD/FMUL/FSUB/FSUBR/FDIV/FDIVR; FCOM/FUCOM and their pop forms;
FSQRT; plus this continuation's FRNDINT, FTST, FCOMI/FUCOMI/FCOMIP/FUCOMIP.
The opt-in flag is `SKR_DIAGNOSTIC_X87_SOFTFLOAT`, together with
`SKR_DIAGNOSTIC_TRACK_OS_XMM` and the ext80 library. No CPUID flag changed.

Validation: `make check-x64-x87-arithmetic` runs the host guest/native
instruction oracle plus ordinary and diagnostic default-disabled profiles.
The extended host corpus passes 58,688 instruction comparisons and 44 focused
guest controls. Corpus digest (reference/ARM comparison input):
`43686b46d898218442200fd124d065e98f816b74d8e65abf67a1332d0974a36f`.
Controls cover LOCK/#UD ordering, #NM before deferred #MF, canonical DS/SS
faults, atomic split-page reads, MMIO refusal, address-size/REX/FS/RIP
addressing, instruction-fetch priority, and deferred divide-by-zero.

Native flag-comparison checks revealed behavior to preserve explicitly:
FCOMI/FUCOMI preserve C1 unless there is a stack fault; unmasked denormal
still writes CF/PF/ZF while suppressing pop. Invalid operand suppresses
CF/PF/ZF, but OF/SF/AF are cleared. The checked Intel SDM instruction page
lists unconditional C1 clearing, contrary to the measured host result;
the regression preserves raw native state comparison, not that prose rule.
Sources consulted:
- https://intel.github.io/SDM/instruction/FCOMI-FCOMIP-FUCOMI-FUCOMIP.html
- https://intel.github.io/SDM/instruction/FRNDINT.html
- https://intel.github.io/SDM/instruction/FTST.html

Logs: `/workspace/scratch/2c4a84bc3181/x87-arithmetic-logs/`.
`run-inherited.log` records original passing scope; the extended log records
the latest result. Intermediate mismatches were diagnostic development, not
accepted guest behavior. ARM/Switch execution is still owned by root.

Remaining contract gaps: transcendentals, BCD, many existing stack-state fault paths, reserved PC=01,
and repeated/conflicting prefix handling are not qualified. This is not a
complete FPU and must not enable CPUID.FPU. Root owns environment/control
operations; do not overwrite that parallel work.

## Conversion checkpoint

Added FILD signed16/32/64, FIST and FISTP signed16/32, FISTP signed64, and
rounded FST/FSTP float32/64 through the same optional backend. This replaces
the old exact-normal-only real store path only in the opt-in profile. The
normal and TRACK_OS_XMM-only profiles retain their previous behavior.
FISTTP remains outside scope (SSE3 extension).

The host check now passes 60,899 guest/native comparisons and 70 targeted
controls, including stack overflow/underflow, all four rounding directions,
masked/unmasked operand/overflow/underflow/precision exceptions, suppressed
stores and pops, split-page write rollback, #NM/#MF, and default refusal.
No numerical-library corpus was repeated. Conversion digest:
`fe6f40faea2dec0ece10ee51719ad368649c642949a2c880ba4abd932fb66bbe`.
The arithmetic digest is unchanged. For cross-target checking the binary
accepts arithmetic and conversion digests as its first and second arguments.
On AArch64 it also runs reference and native engines and compares both digests.

Latest logs: `check-conversions.log`, `build-conversions.log`,
`run-conversions.log` in the same scratch log directory. Hardware Switch
execution and mixed-lane integration still require the parent's validation.
