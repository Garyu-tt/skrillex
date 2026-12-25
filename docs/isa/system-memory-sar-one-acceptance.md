# System 16-bit memory SAR-by-one — acceptance matrix

Status: narrowly scoped Linux-replay compatibility fix; hardware and full guest replay remain separate gates.

## Exact observed stop

Issue [#218](https://github.com/Garyu-tt/skrillex/issues/218) records the guest bytes:

`66 41 D1 7C 24 1C`

The intended operation is a 16-bit arithmetic right shift by one of the word at `[r12 + 0x1c]`. The 66 prefix selects the word operand; REX.B extends the base register to R12; ModRM/SIB and disp8 encode the memory target.

The implementation must remain limited to this System-mode flat-memory form. It must not accidentally enable LOCK, MMIO, segment overrides, 32-bit address-size override, unrelated D1 group members, or other shift counts.

## Architectural result

- Result is arithmetic sign-fill of the original bit 15, shifted right once.
- CF is original bit 0.
- OF is zero for the one-bit form.
- SF and ZF reflect the 16-bit result.
- PF reflects even parity of the low result byte.
- AF is undefined; tests must compare only architecturally defined flags.
- DF and all non-arithmetic preserved flags remain unchanged.
- No GPR, including R12, is modified.

Reference vectors recorded in #218 include 0000→0000, 0001→0000, 8001→c000, 8000→c000, ffff→ffff, 7fff→3fff and 0002→0001. The defined arithmetic flag mask is 0x8c5; keep architectural RFLAGS bits distinct from internal USIR flag masks.

## Memory transaction requirements

The operation is a checked 16-bit read-modify-write, not a speculative partial store.

- A word wholly within one writable RAM page commits exactly two result bytes.
- A word split across two RAM pages commits only if both translations and both writes succeed.
- A write-protection fault on either page leaves both data bytes unchanged and preserves RIP, RFLAGS, defined-flags state and all GPRs.
- Failed writes must not publish page-table accessed/dirty updates for a rejected transaction; assert the exact expected leaf entries.
- Cross-page MMIO, unmapped memory and unsupported memory types fail closed.
- Adjacent bytes and unrelated page-table entries remain unchanged.

## Candidate evidence

[PR #1846](https://github.com/Garyu-tt/skrillex/pull/1846) adds a write-protected first-page cross-page regression to the existing focused System paged tests. Its description reports an exact-head hosted build/run PASS. It is Draft and stacked on #1845, #1470 and the SAR implementation; it must not be merged out of order.

## Required acceptance sequence

1. Run the focused x64-paged regression in reference and native modes on the exact candidate head.
2. Run strict host compilation with warnings-as-errors and the existing host sanitizer suite.
3. Run AArch64/QEMU execution and compare architectural results with an independent native x86 reference.
4. Verify all positive vectors and negative controls: LOCK, segment prefixes, address-size override, non-/7 group members, MMIO, unmapped and write-protected first/second pages.
5. Re-run the exact Linux replay against the unchanged guest kernel. Record the actual stop bytes or an observed init marker; do not infer boot progress from unit tests.
6. Only after the host and replay evidence is complete, consider controlled physical Switch validation.

No step may be represented by another: a focused test pass is not a Linux boot, and a Linux replay is not physical-device qualification.
