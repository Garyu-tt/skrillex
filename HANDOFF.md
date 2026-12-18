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

## Register primitives checkpoint

The opt-in register dispatcher adds FXAM, FFREE, FINCSTP/FDECSTP, FNOP, and
the complete FLD1/FLDL2T/FLDL2E/FLDPI/FLDLG2/FLDLN2/FLDZ constant set.
Constants honor RC while ignoring PC and do not raise precision; masked
and unmasked stack overflow is handled. FXAM preserves sign classification
even for empty slots and classifies unsupported encodings without exceptions.
Native checking confirmed FFREE clears C1. A small 262-case addendum covers
the new forms, all RC/PC settings, stack overflow, FXAM edge classes and TOP
wraparound. `check-register.log` records 61,161 total host/native comparisons.

Arithmetic and conversion digests remain unchanged. The new register digest
is printed on the third result line and can be passed as argv3 on AArch64.
Further FLD ST/FXCH/FST ST/FCMOV and sign-operation stack behavior is next.

## Register transfers and conditional moves checkpoint

Added all eight FCMOV conditions for ST0..ST7; repaired FLD ST, FXCH,
FST/FSTP ST, FCHS/FABS masked/unmasked stack behavior in the opt-in profile.
FLD with an empty source reports underflow even when the push slot is full.
Masked FXCH replaces each empty input with indefinite and exchanges it with
the other input. FCMOV checks stack validity even when its condition is false,
and successful FCMOV preserves C1. These details were checked against native
execution, including SNaN/unsupported payload transfers without quieting.
Undefined required integer condition flags leave execution unsupported without
mutating x87 state. Header dependencies now include both optional x87 helpers,
so changing them rebuilds consumers.

`make check-x64-x87-arithmetic` passes 63,673 guest/native comparisons and 86
focused controls. Added register cases cover all encodings, representative
ST0/ST1/ST7 aliases, stack-full/empty combinations, both invalid masks,
all CF/ZF/PF inputs, and #UD/#NM/#MF priority. This added 2,512 native cases;
it did not repeat or expand the underlying numeric backend qualification.
The register digest is now
`585bcda4d79645bc2b0071c2686ea7c0d8b5f8cae589a415d7efe9ccdf2b6462`;
the arithmetic/conversion digests remain unchanged. `check-stack.log` is the
latest full check. CPUID remains unchanged; scale/remainder/transcendental
instructions and other gaps still prevent declaring complete FPU support.

## Scale/extract checkpoint

FSCALE and FXTRACT are now dispatched through the optional x87 backend.
Imported `extF80_scale.cc` and `extF80_extract.cc` byte-for-byte from the same
Bochs commit `0fa85971024ed751d9660a3c9fdc56df07e6984b`; verified both upstream
Git blob identities and added them to the SHA-256/size/URL manifest. The vendor
verifier now checks 30 ext80 files plus the unchanged shared source set. Both
retain the original BSD notice; no Bochs CPU dispatcher was imported.

Added 738 native instruction comparisons: scale truncation, huge exponents,
normal/subnormal/pseudo encodings, NaNs/infinities/zero, masked and unmasked
exceptions, full/empty FXTRACT stack, PC independence and all RC values.
The host run passes 64,411 total comparisons and 94 controls.
Arithmetic/conversion/register digests are unchanged; transform digest:
`67a978dc76b0be0842054afd5d3842d9cdc8a1d06ac5034b6d38a49248b26b56`.
The binary accepts this as optional argv4. Logs: `verify-transform-vendor.log`,
`run-transform.log`, and `check-transform.log`.

## Partial-remainder checkpoint

FPREM and FPREM1 now execute using a bounded portable integer reduction in
the existing ext80 wrapper. Each partial step divides at most 63 shifted
significand bits and reduces the dividend by at least 32 exponent bits;
C2 requests another guest instruction. Completed reductions expose Q0/Q1/Q2
through C1/C3/C0, with truncation for FPREM and nearest-even quotient for
FPREM1. Signed zero, invalid inputs, denormals, stack faults, PC/RC independence,
and masked/unmasked operand/underflow cases are included.

No additional upstream source was imported for remainder: existing pinned
classification, NaN propagation and packing helpers are reused. The division
loop uses uint64 operations with explicit carry and never uses host float,
host long double, compiler-specific int128 or an unbounded host loop.
The upstream Bochs partial-remainder implementation was consulted as a primary
reference; its old CPU compatibility dependencies were not introduced.
Architecture references:
- https://intel.github.io/SDM/instruction/FPREM.html
- https://intel.github.io/SDM/instruction/FPREM1.html
- https://github.com/bochs-emu/Bochs/blob/0fa85971024ed751d9660a3c9fdc56df07e6984b/bochs/cpu/fpu/fprem.cc

`make check-x64-x87-arithmetic` passes 64,741 guest/native comparisons and 102
controls, adding 330 remainder cases. The native oracle compares completed
loops because intermediate partial results may depend on the CPU's reduction
size. The guest path independently checks the required exponent progress at
each partial step. Explicit cases cover nearest-even ties, operand signs,
63/64-bit reduction boundaries and fractional carry; no numerical-library
qualification campaign was repeated.

The first three digests remain unchanged. Transform digest/argv4 is now:
`31777643afd03252dbeb4ad660869179ac5b57e75e77f5d7c7999258a969116a`.
Latest log is `check-remainder.log`. Remaining x87 work includes transcendental
and BCD operations, numeric PC=01 and additional-prefix behavior; FPU is still
not advertised by this lane. Parent owns integration and hardware validation.
