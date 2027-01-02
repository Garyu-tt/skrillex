# Linux System-mode 16-bit memory SAR acceptance

Status: implementation gap analysis; no opcode support is claimed by this note.

## Reproducer

The reported instruction is:

```text
66 41 D1 7C 24 1C
```

Decode:

- `66`: 16-bit operand-size override.
- `41`: REX.B, extending the SIB base to R8.
- `D1 /7`: shift r/m16 right arithmetically by one.
- `7C`: ModR/M `mod=01, reg=111 (/7), r/m=100` (SIB follows).
- `24`: SIB scale 1, no index, base R12 (REX.B extends base field 4).
- `1C`: signed disp8 +28.

Thus the operand is a 16-bit read/modify/write at `R12 + 0x1c`, not a register destination. The base register must be sampled from the guest machine state at the memory-dispatch boundary.

## Current implementation boundary

In `source/x64_lift.c`, the immediate shift decoder has a narrow System-mode exception for `C1 /5` with a 16-bit register operand. The `D1` path selects an immediate count of one, but the current `word_shr` predicate explicitly requires `opcode == 0xc1` and `mod == 3`. The ordinary shift lifter consumes a register destination; this does not establish memory RMW support for the reproducer.

Do not broaden the predicate alone: doing so would route a memory operand through register lifting and could produce incorrect semantics.

## Required implementation contract

1. Decode the full instruction without reading beyond the supplied byte span; distinguish truncated SIB/displacement from unsupported forms.
2. Preserve the 16-bit operand width, signed arithmetic shift, REX.B base extension and disp8 sign extension.
3. Dispatch exactly one isolated memory access with read/modify/write semantics; do not treat the memory operand as a register.
4. Read the old 16-bit value, arithmetic-shift it by one, and stage only the low 16-bit store. Preserve adjacent bytes.
5. Set CF from the last bit shifted out; set SF/ZF/PF from the 16-bit result; OF is cleared for SAR count one; AF is undefined. Preserve unrelated flags and their definedness.
6. Reject unmapped, read-only, cross-boundary and MMIO operands according to the existing memory transaction contract; no partial write on failure.

## Acceptance matrix

- Exact six-byte reproducer with positive and negative operands.
- Base-register extension R12 and nonzero displacement.
- Sign bit set and clear; carry bit set and clear.
- Adjacent-byte canaries before and after the 16-bit operand.
- Unmapped and end-of-RAM boundary failures with no partial write.
- Truncation after each prefix/opcode/ModR/M/SIB/displacement byte.
- Flat and System profiles remain distinct; no widening of unrelated 16-bit forms.
- Host regression, sanitizer build, AArch64/QEMU regression and Linux replay evidence on the exact commit.

This document records the gap and test contract only. It does not claim that the instruction is implemented or that a Switch/Linux guest has been validated.
