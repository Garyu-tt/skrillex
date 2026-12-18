# SSE logical, unpack and movemask handoff — 2026-12-18

Branch `feat/sse-bitwise-unpack-20261218` starts from root integration
`b6c7f2c83b01e3c07c8a1f8faa16289b01e0f523`. This lane adds no CPUID or guest
changes, no system opcode enums and no numerical vendor dependency.

## Implemented

| Instructions | Existing execution path |
|---|---|
| ANDPS/ANDPD | XMM PAND |
| ANDNPS/ANDNPD | XMM PANDN, complement destination then AND source |
| ORPS/ORPD, XORPS/XORPD | XMM POR/PXOR |
| UNPCKLPS/UNPCKHPS | Full-vector PUNPCKLDQ/PUNPCKHDQ |
| UNPCKLPD/UNPCKHPD | PUNPCKLQDQ/PUNPCKHQDQ |
| MOVMSKPS/MOVMSKPD | Existing sign-mask path with four/eight-byte components |

The dedicated prefix decoder runs before older ORPS/XORPS aliases. It retains
REX.R/B, ignores REX.W, cancels REX when followed by a legacy prefix, enforces
the 15-byte instruction boundary and stages full 16-byte RAM operands with
shared SIMD control, alignment and address checks. MOVMSK is register-only,
zeroes all GPR bits above its mask and publishes RSP destinations correctly.
Ordinary PMOVMSKB retains its existing default one-byte component width.
These are bit operations: MXCSR and x87 state do not change, even for NaN-like
payloads, unmasked SIMD state or pending x87 exceptions.

Instruction semantics and encodings follow Intel's
[Volume 2A](https://cdrdv2-public.intel.com/868140/253666-089-sdm-vol-2a.pdf) and
[Volume 2B](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-2b-manual.pdf)
instruction entries. The source and result observations below are independent
checks on native hardware.

## Validation completed

On the local AMD EPYC 9V74, GCC 14.2:

- 1,280 real AMD64 instruction cases PASS, including extended XMM registers,
  aliases, ignored REX.W and MOVMSK GPR/RSP destinations. Native fixtures load
  MXCSR `003f`, verify its preservation and compare the entire relevant XMM state.
- 1,636 guest cases PASS: the same values plus page-boundary reads, FS/GS,
  address-size override, RIP-relative and extended SIB forms, page-table A-bit
  aliasing, LOCK/CR0/CR4 priority, alignment, page permissions, MMIO refusal,
  noncanonical #GP/#SS and decoder boundaries.
- UBSan repeats the native and guest checks successfully; ordinary profile
  refusal PASS. Regression fingerprint: `b63a7dc22b841f75`.
- The existing complete SSE startup fixture PASS under UBSan. Ten former
  OR/XOR prefix refusals are now positive decode controls; noncanonical OR/XOR
  controls now expect the shared executor's #GP/#SS outcomes.
- A separate agent reviewed the frozen production diff and found no blocker
  in mappings, operand order, mask width, RSP updates or decoder precedence.
  That reviewer did not repeat numerical tests.

Full logs: `/workspace/scratch/bbd0941aa1fa/sse-bitwise-validation/`.
Successful files are `native.*`, `ubsan.*`, `related.*`, `build2.*` and
`ubsan-build.*`. The first fixture compile failed on three misleading-indentation
warnings, corrected before all successful runs. No production behavior failed.

Build targets: `build/x64-sse-bits`, `build/x64-sse-bits-default`, and the same
names under `build/aarch64/`. Both `check` and `check-aarch64` explicitly depend
on these late-included targets, as well as running them through their test lists.

Physical/ARM validation and actual stock-guest execution are root-owned. Do not
claim this component result as a KDE boot. Other unimplemented SIMD families
and broader prefix/address/#AC edge cases still prevent release capability
qualification; no extra local testing is needed before integration.
