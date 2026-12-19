# P1 diagnostic MMX state transfer — 2026-12-18

## Accepted scope

The diagnostic `SKR_DIAGNOSTIC_TRACK_OS_XMM` profile now implements EMMS and
the MMX MOVD/MOVQ transfers between the eight physical MMX registers, GPRs
and staged RAM. The MMX view shares the existing x87 register bank. Writes
set the exponent to `ffff`, MMX operations mark registers occupied and reset
TOP, and EMMS marks them empty. These paths preserve the x87 control state,
MXCSR/XMM state and flags. EM, TS and pending x87 exceptions are checked
before operand access; MMX does not require CR4.OSFXSR.

The change also corrects the existing FNSAVE full-tag reconstruction: each
occupied physical x87 value is classified when serialized. A real AMD64
FRSTOR→FNSAVE control reproduces the `55ff`→`a1ff` classification without an
intervening MMX operation. The original wire codec is unchanged.

## Qualification

Evidence is sealed in `docs/evidence/p1-mmx-state-transfer-20261218/`.
`source-freeze.json` pins the exact production/test bytes and the original
parent. A fresh continuation verified every listed hash before importing
the completed ARM results. The ARM donor remained clean at commit
`f393c2468a791dbaf3c8d740eebcc2539623e246`, tree
`a3a37993b2203f63f440b75341591e6fed73adf5` before and after the build.

| Check | Result |
| --- | --- |
| Reference register/address/state/fault controls | 1129 PASS |
| Actual AMD64 instruction oracle | 181 PASS |
| AArch64 GCC Cortex-A57 static build, qemu-aarch64 reference | 1129 PASS |
| AArch64 native translator under qemu-aarch64 | 1129 PASS |
| Default-disabled profile | PASS on both architectures |
| Legacy-context controls | PASS on both architectures |
| Default `x64_run.c`/`x64_lift.c` objects against parent | Byte-identical on both architectures |
| ASan/UBSan | PASS with leak detection disabled |
| Independent coordinator source review and rebuilt AMD64 controls | PASS for this scope |

The first sanitizer attempt failed because LeakSanitizer cannot operate
under the environment's ptrace. Its raw failure is retained, together with
the same-binary rerun with leak detection disabled. No leak-check success
is claimed.

## Boundaries

This is a transfer/state subset, not a complete MMX feature. CPUID.MMX
remains zero; default production objects are unchanged. Arithmetic MMX,
complete prefix/address-size handling and architectural LOCK #UD delivery
are not qualified. The independent LOCK-memory controls verify clean
refusal without retirement, MMIO or state mutation, not #UD delivery.
The prepared API also refuses RFLAGS.AC, so this is not #AC qualification.

The ARM runs are hosted qemu-aarch64 qualification, not a physical Switch
run. They do not establish guest SMP, KDE, guest graphics or acceleration.

## Integration

Append new enum values without renumbering existing ones. Keep MMX
classification explicit; do not extend the numeric XMM range across these
opcodes when merging PMINUB or FX control changes. Re-run the affected
integration controls after resolving those shared-source conflicts.
