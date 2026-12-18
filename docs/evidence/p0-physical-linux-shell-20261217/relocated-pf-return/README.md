# Retire the page-fault latch after a relocated outer IRET

## Physical trigger

The diagnostics-only runtime `5128110fb3f3d89f1292a52490ea6da342bff2ef`
reproduced S13 exactly on the physical Switch Lite: RIP `0x4a9089`, 121,284,100
retired instructions, 29,264 calls and 13,407,432 native synchronizations.
It ran for 163.75 seconds, with raw status 3. The captured fault was a user
write to a non-present page (`error=6`, address `0x5f5f48`) in the pinned
BusyBox writable BSS. WP and NX remained enabled.

The CPU was already at CPL3 (`CS=0x33`, `SS=0x2b`), while `pf-active=1`
still referred to the old entry-stack frame at `0xfffffe0000002fd8`.
The final slice recorded one successful IRET. The full raw archive is pinned
in `physical-s14.json`; `physical-s14-fault.log` is its exact final 12 runner
lines, with full-log and excerpt SHA256 recorded separately. No init-script
body marker or interactive guest shell was observed.

The independently pinned Linux source analysis is retained in
`../page-fault-report/INDEPENDENT_REVIEW.md`: native CPL3 exception entry uses
the entry stack, `sync_regs` copies the frame to the task stack, and a valid
non-PTI IRET returns from that task stack. Comparing only the frame address
left the internal supervisor-handler latch set after the outer return.

## Narrow change

Only the existing successful IRET branch in `source/x64_run.c` changes.
After the full frame/selector/canonical/RFLAGS/GDT checks have succeeded,
the active-PF latch clears for a return to CPL3 as well as for the original
exact-frame match. A different-frame supervisor return keeps the latch.
Invalid IRET returns before the clearing condition. PF delivery, repeated
fault refusal inside a handler, memory permissions, CPU identity, state ABI,
kernel, initramfs and execution limits are unchanged.

## Meaningful regression

The existing privilege fixture first takes a real CPL3 page fault through
TSS.RSP0. It then copies the five IRET words to a different supervisor stack
and executes the actual IRET. Four scenarios verify a valid outer return,
a different-frame CPL0 return, a null code selector and an absent frame page.
The valid outer return must allow a fresh PF on the same still-forbidden
access, with the data page permissions and destination register unchanged.

`old-regression.json` and `.log` retain strict compilation success and the
old `5128110` failure at the assertion that the latch clears. The exact same
test source passes with this change. `narrow-regression.json` and `.log`
record the strict build and passing privilege, fault and GDT suites on the
x86-64 host. Those existing suites also cover nested-handler refusal,
same-CPL exact-frame recovery and failed IRET transaction behavior.

`INDEPENDENT_REVIEW.md` records separate source/test review. These host
regressions are not physical execution evidence for the fix; S15 is the
next physical boundary.
