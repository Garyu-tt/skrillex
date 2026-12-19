# P1 diagnostic FX state controls — 2026-12-18

## Change

The diagnostic `SKR_DIAGNOSTIC_TRACK_OS_XMM` profile gains legacy-layout
FXRSTOR, LDMXCSR and STMXCSR. REX.W selects the FX pointer layout while MXCSR
access remains four bytes. REX.R does not extend an opcode group; REX.B/X
continue to select effective-address registers. Existing wide FXRSTOR now
normalizes reserved FCW bits and derives FSW.ES/B from restored masks and
exception flags. Alignment and reserved-MXCSR faults use the guest exception
delivery path.

Both restore layouts reconstruct the opaque 80-bit x87 bank through TOP and
the abridged FTW, then restore MXCSR and all sixteen XMM registers. The guest
model's legacy selector layout follows the Intel SDM. A fixed `0xffbf`
MXCSR mask is used; an image's MXCSR_MASK cannot enable reserved bits or DAZ.
All memory is staged before state changes or stores. Reserved-bit rejection
does not commit architectural state or page-table A/D changes. Stores
invalidate translated code. Control-register checks precede operand access.

## Evidence and acceptance

The complete source patch, input hashes, commands, raw outputs and earlier
failed probes are in `docs/evidence/p1-fx-controls-20261218/`. Verify the
sealed package with:

```sh
python3 docs/evidence/p1-fx-controls-20261218/verify.py
```

The frozen parent is `f393c2468a791dbaf3c8d740eebcc2539623e246`, tree
`a3a37993b2203f63f440b75341591e6fed73adf5`. An isolated WSL donor clone stayed
clean and unchanged throughout qualification. The finished driver returned
zero after 18 compiler/execution/object-comparison commands. This is hosted
testing; no physical Switch was changed or tested by this patch.

| Check | Result |
| --- | --- |
| Original parent witness for all three missing instructions | Clean unsupported stop, zero retirement |
| Production paged FX controls on AMD64 host | PASS |
| Default-disabled profile and related SSE regressions | PASS |
| AArch64 GCC Cortex-A57 static build, qemu-aarch64 reference and native translator | PASS |
| AArch64 default-disabled profile and related SSE regressions | PASS |
| AArch64 default `x64_run.c`/`x64_lift.c` objects against parent | Byte-identical |
| Real AMD64 common-field restore oracle, build host and Windows WSL | 133,121 restores each PASS |
| Real AMD64 MXCSR oracle, build host and Windows WSL | 32,768 values each PASS |
| Real AMD64 memory/control fault oracle, each host | 3 successes, 16 #GP, 3 #PF PASS |
| Separate FXRSTOR read-span probe, each host | 64 observations; both layouts require the full 512-byte range |
| ASan/UBSan, leak detection disabled | PASS |
| Independent source review and fresh `-O0` targeted/default builds | PASS |

The restore oracle enumerates every FCW value, every FSW value and all FTW/TOP
combinations. It checks normalized controls, full-tag reconstruction, opaque
register payloads, XMM bytes and MXCSR. The paged production fixtures cover
all REX prefixes, SIB/RIP-relative addresses, two-page transactions, read-only
and inaccessible pages, MMIO refusal, invalid-MXCSR and alignment #GP frames,
#NM/#UD control gates, and split instruction fetches.

## Pointer/selector qualification boundary

The first native oracle used nonzero FCS/FDS values. On the observed AMD host
the subsequent FXSAVE returned zero selectors despite CPUID.7.EBX[13] being
zero. The original source and failed assertion are retained, including the
nonzero input values. This failure is **not** counted as a passing native
comparison. The final common-field oracle deliberately uses FCS=FDS=0;
its qualified pointer checks run only with a reconstructed pending x87
exception, avoiding the documented AMD error-pointer restoration difference.
The separate WSL host reports GenuineIntel with the selector-deprecation bit
set and passes the same common-field corpus.

Nonzero legacy selector preservation and unconditional error-pointer restore
in the virtual CPU are specification-derived policy, exercised by production
fixtures. They are not claimed as native differential coverage on these
hosts. The relevant primary references are Intel SDM Volume 1, section
"x87 FPU Instruction and Data Pointers", and the AMD FXRSTOR instruction
description:

- https://cdrdv2-public.intel.com/825743/325462-sdm-vol-1-2abcd-3abcd-4.pdf
- https://www.amd.com/content/dam/amd/en/documents/processor-tech-docs/programmer-references/26569.pdf

## Remaining boundaries

CPUID.FXSR/SSE/SSE2 remain clear. The new controls are default-disabled; the
existing guest OS is unchanged. OSFXSR=0 restore, address-size/segment-prefix
completeness, architectural LOCK #UD, noncanonical #GP/#SS and #AC remain
outside this diagnostic scope. Unsupported MMIO never invokes a device
callback. No full baseline ISA, guest userspace, guest SMP, KDE or graphics
acceptance follows from these controls.

When merging MMX and PMINUB, append enum values and classify new families
explicitly. Do not extend an old numeric XMM range across neighboring MMX or
FX opcode values. The shared decoder/runtime changes require the targeted
integration regressions after conflict resolution.
