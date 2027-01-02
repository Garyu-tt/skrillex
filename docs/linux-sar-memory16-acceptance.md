# System-mode 16-bit memory SAR-by-one acceptance

Status: implementation plan for issue [#218](https://github.com/Garyu-tt/skrillex/issues/218). This document does not claim the instruction is implemented or that a Linux replay has passed.

## Exact reported instruction

The diagnostic guest stops at:

```text
66 41 D1 7C 24 1C
```

The encoding is:

- `66`: 16-bit operand-size override;
- `41`: REX.B, selecting R12 as the SIB base;
- `D1 /7`: shift group, arithmetic right shift by one;
- `7C 24`: ModR/M and SIB for a memory operand based on R12;
- `1C`: signed 8-bit displacement +0x1c.

Expected decode: `sar word ptr [r12+0x1c], 1`.

## Deliberately narrow implementation contract

Implement only this system-mode flat-RAM form in the initial change:

- opcode `D1`, ModR/M extension `/7`;
- memory destination, 16-bit operand width;
- implicit count one;
- ordinary flat address calculation, including REX.B and SIB;
- a checked RAM read followed by a staged 16-bit write.

Do not broaden this change to LOCK, MMIO, FS/GS, address-size overrides, other shift-group extensions, byte/dword/qword operands, or count-from-CL forms. Unsupported forms must retain the existing interpreter fallback/unsupported boundary without partially mutating guest state.

## Architectural result and flags

For old 16-bit value `x`, the result is arithmetic sign-preserving right shift by one.

- CF receives original bit 0.
- OF is defined as zero for count one.
- SF and ZF derive from the 16-bit result.
- PF is even parity of the result's low byte.
- AF becomes undefined.
- DF and all non-arithmetic flags are preserved.

Tests must compare architectural RFLAGS independently from USIR's internal flag-definedness mask. Do not conflate undefined AF with a zero-valued AF bit.

## Required regression matrix

1. Decode the exact six-byte sequence and assert the effective address is R12 + 0x1c, width is two bytes, direction is read-modify-write, and count is one.
2. Differentially compare result and architectural flags with an independent native x86-64 `SARW` + `PUSHFQ` oracle for representative values: 0, 1, 0x8001, 0x8000, 0xffff, 0x7fff and 2.
3. Verify all GPRs are unchanged and bytes adjacent to the two-byte destination are untouched.
4. Reject writes to read-only memory without changing either byte or flags; retry behavior must remain at the faulting guest PC.
5. Reject cross-page and MMIO destinations in this initial RAM-only scope.
6. Exercise the memory-management path's accessed/dirty-bit behavior and ensure a failed/staged write does not publish a partial architectural store.
7. Confirm unsupported neighboring encodings remain unsupported/fallback-safe.

## Acceptance evidence

- Strict host regression PASS.
- ARM64/QEMU regression PASS against the same fixtures.
- Switch target build PASS.
- A fresh replay of the unchanged Linux diagnostic input, recording either a later exact stop-byte sequence or an explicit init marker.
- Source revision, exact command, target, and output captured for every result.

The Linux kernel and guest userspace remain unchanged. A successful unit test is not a guest-boot result. Base implementation on the tested #214 work or an accepted descendant, and preserve that dependency explicitly in the eventual PR.
