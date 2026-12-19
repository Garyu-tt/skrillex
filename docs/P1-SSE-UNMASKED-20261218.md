# Unmasked SSE/SSE2 arithmetic

The opt-in `SKR_DIAGNOSTIC_SSE_UNMASKED` profile completes exception delivery for
the existing ADD/SUB/MUL/DIV/SQRT PS/PD/SS/SD families. It requires the existing
`SKR_DIAGNOSTIC_SSE_SOFTFLOAT` profile. The older masked profile keeps its
conservative refusal of unmasked MXCSR; neither profile advertises CPUID.SSE,
SSE2 or FXSR.

## Behavior

The new C-ABI entry points pass the actual exception masks into the existing
integer SoftFloat implementation. Mask-dependent underflow and overflow flags
cannot be reconstructed from an all-masked calculation. FTZ applies only while
underflow is masked. All lanes are staged before the destination is committed.

New exception flags are accumulated across the packed operation. An unmasked
pre-computation exception suppresses new post-computation flags. Incoming sticky
flags remain set but do not cause another exception on their own. An unmasked
exception commits the appropriate MXCSR flags, preserves all XMM bytes, and
delivers vector 19 (#XM), or vector 6 (#UD) if CR4.OSXMMEXCPT is clear. Both fault
frames save the instruction's original RIP and RF without an error code.

LOCK/CR0/CR4 gates and memory faults precede arithmetic. Valid RAM operand reads
commit accessed bits, including when arithmetic later faults; they never dirty
the operand. MMIO remains refused without a device callback. Reserved MXCSR
bits remain outside the diagnostic contract and are refused before operand
access. This change does not broaden address exception classification.

The exception rules follow [Intel SDM Volume 1, sections 11.5.2–11.5.3](https://cdrdv2-public.intel.com/843827/253665-sdm-vol-1-dec-24.pdf).

## Reproducible checks

```sh
make -j2 check-x64-sse-unmasked
make -j2 check-x64-sse-softfloat
make -j2 check-x64-sse-unmasked-aarch64
make -j2 build/ld16-reference-sse-unmasked
make -j2 build/aarch64/ld16-fixed-replay-sse-unmasked
```

The dedicated regression checks 3,584 instruction cases against native AMD64
arithmetic and real SIGFPE/#XM contexts. It covers all 20 instruction forms,
all 64 exception-mask combinations, mixed packed lanes, RC/DAZ/FTZ, exact tiny
results, overflow/inexact interactions, and existing sticky flags. An additional
20 exact arithmetic cases prove that unmasked sticky flags alone do not trap.
Seven controls check control, LOCK, alignment, page-fault and MMIO priority.
A guest handler executes LDMXCSR and IRETQ and retries DIVSS successfully.

The corpus is fixed by `tests/fixtures/x64_sse_unmasked_sha256.txt`:

`8229f8e44bdc42ddfd9f0523be34405c34b041618201f1d91597774332b768eb`

The same corpus checks both execution engines where native translation is
available. On AMD64 the expected result comes from actual processor operations;
on AArch64 it comes from the portable evaluator and must match the independently
recorded AMD64 corpus. The GitHub workflow runs the new check with UBSan on
native AMD64 and ARM64 alongside the earlier masked profile.

Local validation used GCC 14.2.0 on AMD EPYC 9V74. The new corpus, all priority
controls, sticky-only controls and handler retry passed with UBSan. The earlier
masked regression still passes all 32,513 controls and its original corpus;
both older disabled profiles also pass. The host reference runtime target links
successfully. ARM64 and physical Switch execution
remain to be run for this new change; configuring a workflow is not an ARM
execution claim.

## Remaining AMD64 baseline work

This closes the unmasked arithmetic path for five operations; it does not
complete the SSE/SSE2 instruction sets. Conversions, comparisons, MIN/MAX,
approximation operations and remaining SIMD integer forms still need coverage.
Existing FXSR boundaries also include OSFXSR=0 restore semantics, complete
prefix/address handling, architectural LOCK, noncanonical #GP/#SS and #AC.
The separate x87 baseline is still incomplete. No stock guest image is modified,
no ISA gate is bypassed, and no new Linux/KDE/physical-rendering result is claimed.
