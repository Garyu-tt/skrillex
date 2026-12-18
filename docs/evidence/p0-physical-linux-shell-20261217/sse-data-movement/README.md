# Physical S15 SSE data movement continuation

## Boundary and scope

Physical Switch sample S15, using runtime `8ccef3e3`, entered the pinned
BusyBox x86-64 ELF and stopped at RIP `0x4a8045` on
`66 0f 6e 44 24 64` (`MOVD xmm0, dword [rsp+0x64]`). This patch enables that
instruction and the nearby pinned startup sequence: `MOVD xmm, r32`,
`PUNPCKLDQ xmm, xmm`, and `MOVQ m64, xmm`.

These forms exist only under the existing `SKR_DIAGNOSTIC_TRACK_OS_XMM`
profile. The default profile and CPUID SSE/SSE2 advertisement are unchanged.
Other SSE forms, REX.W forms, address/segment/repeat/lock overrides, unpack
memory operands, and register MOVQ stores remain unsupported.

Memory transfers use the existing paged RAM transaction path with CPL-aware
permissions, canonical addresses, deferred A/D updates, and no MMIO callbacks.
MOVD clears the destination's upper 96 bits. PUNPCKLDQ takes both old inputs
before modifying a destination, including when both registers are the same.
MOVQ writes eight bytes and preserves its source. SIMD control checks deliver
faults at the instruction RIP: CR0.EM or disabled CR4.OSFXSR produces #UD;
CR0.TS produces #NM after those checks. Neither fault pushes an error code.
The diagnostic profile's existing state validation excludes RFLAGS.AC.

## Recovery provenance

The production changes and regression were already uncommitted in the previous
session's `skrillex-p0-physical` worktree. On 2026-12-18 at 00:53 UTC the
continuation copied all 17 dirty/untracked files byte-for-byte into an isolated
worktree based on `8ccef3e385d06526ba4d58b7fbf09d33cea7a596`. A SHA256 manifest,
tracked binary diff, and full file tar preserve that original WIP in the session
scratch checkpoint. The original source worktree remained unchanged. No
semantic production edits were required during this recovery.

`final-candidate.json` and `final-old-negative.json` are preserved previous
session receipts. The latter builds baseline production successfully and fails
on the exact physical MOVD witness with UNSUPPORTED_GUEST at RIP 0x4a8045,
using the same test hash as the passing candidate. Earlier fixture failures
are retained for provenance; the missing GDT metadata correction is explicitly
recorded in `old-decoder-negative.json`.

## Validation

`continuation-validation.json` records a fresh run of the focused diagnostic
and default-profile tests and the normal interrupt regression. The diagnostic
test covers the exact physical bytes, all 16x16 register pairs, adjacent
startup instructions, fault priority and frames, cross-page reads/writes,
permission failures, MMIO refusal, truncated fetches, and state preservation.
`continuation-adjacent.json` also records a passing diagnostic stack suite.
An independent agent reviewed the production diff and found no blocking defect.

An optional build of the *default* interrupt fixture with the diagnostic macro
failed its expectation that IRET reject a cleared fixed RFLAGS bit. The same
failure occurs against baseline production, recorded in
`continuation-baseline-interrupt.json`; the existing diagnostic IRET normalizes
that bit. The fixture passes with its normal Makefile configuration. This
pre-existing test/profile mismatch was not changed by this patch.

These receipts establish host USIR behavior only. They are not native AArch64
or physical boot evidence. A subsequent real Switch sample is required to
establish progress beyond S15, and neither the init-script body nor interactive
`uname -m` is claimed here.
