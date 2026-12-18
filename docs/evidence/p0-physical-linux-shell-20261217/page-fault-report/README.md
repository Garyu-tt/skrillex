# Physical sample 13: capture the refused userspace page fault

The physical Switch Lite ran runtime commit
`a0a10b5bf6bcd3138bc64c3500aa3c5b2ca826be` with the unchanged Linux 6.12.117
kernel and BusyBox shell initramfs, native Profile16 and 1536 MiB. It passed
sample 12's address-prefixed CALL and retired 15 further userspace instructions.
It then stopped with `guest page fault`, raw status 3, at RIP `0x4a9089` after
121,284,100 total retirements. The kernel's last serial line remains
`Run /init as init process`; neither the init-script body nor an interactive
guest shell has yet been observed.

## Exact input and instruction

`physical-s13-decode.json` binds the raw archive, runtime source/binary and
pinned static AMD64 BusyBox SHA256
`7ae95c260622412ceba6eb9f45d68f616cdc091a1d71d6c0a08b5875bb2c31dd`.
Its actual bytes at RIP are:

```text
48 89 3d b8 ce 14 00    mov qword [rip+0x14ceb8],rdi
```

The seven-byte instruction writes eight bytes at `0x5f5f48`. This lies in
writable NOBITS `.bss` (`0x5eeda0..0x5f61c8`) within the RW PT_LOAD and outside
GNU_RELRO. The ELF is stripped; this evidence does not establish a libc symbol
name. A normal demand or copy-on-write page fault is possible. ELF permissions
alone do not establish the live guest page-table state.

## Existing dispatch and unresolved cause

The MOV data-access fault takes `report_access_fault` to `memory_fault` and
`deliver_page_fault` in `source/x64_run.c`. In this system-mode path, the helper
returns PAGE_FAULT immediately when `page_fault_active` is already set. It first
updates CR2, but does not attempt another IDT/TSS delivery. Delivery failures
instead return INTERRUPT_FAULT. A successful delivery sets the active latch and
records the original interrupt-frame RSP; only a successful IRET using precisely
that frame address clears it. Both values persist across runner slices.

A stale latch after a guest moves its return frame is therefore a source-backed
hypothesis. It is not yet a physical diagnosis. The pinned Linux entry path can
copy a userspace exception's `pt_regs` from its entry stack to the task stack;
the independent review records the exact source/config distinction. This kernel
has mitigations disabled, so an enabled PTI exit-copy is not the explanation.

## Observational addition

`tools/linux/replay_fault_report.h` prints the existing captured state after the
normal hosted-runner stop line for PAGE_FAULT, INTERRUPT_FAULT or MEMORY_FAULT:

- CS/SS, full RIP/RSP, RFLAGS and the page-fault latch/frame;
- CR2/CR3/CR4 and loaded/control flags, write protection, NX and CR0 extras;
- the access MMU status, valid-bit/error code, linear/table address and width;
- IDT/GDT and cached task-register metadata;
- the **raw last interrupt result** and **final-slice** entry/return counters.

The last interrupt record can be stale or zero: the active guard does not update
it. `pf-error-valid` distinguishes an architectural error code from an unused
field. Numeric status values refer to the committed public enums. The formatter
does not walk guest tables, read guest RAM, invoke MMIO or mutate captured data.
The normal replay result, budgets, guest behavior and exit status are unchanged.
No decoder, exception guard, guest mapping, kernel or BusyBox change is included.

## Focused validation and next boundary

`narrow-regression.json` and `.log` record the strict compiler, the new
`linux-replay-fault-report` target and a syntax check of the actual `replay.c`
consumer with the diagnostic runner macros. The small test checks distinct
64-bit addresses, original versus delivery PF errors, stale successful interrupt
metadata, validity labels, all other stop-status filters, and byte-for-byte
preservation of the supplied state/result. It runs no guest. The standard
host/AArch64 test lists include the target, and all hosted replay targets track
the new header as an input dependency.

These are source/format checks on x86_64, not AArch64 or physical progress.
There is no old-decoder negative control because this change does not alter a
decoder or fix an architectural failure. The next bounded physical attempt
must capture the missing latch, privilege, CR2/error-code and delivery state
before choosing a correct return-tracking change. Working slot A, the shared
IPL, all guest inputs and the original witness remain unchanged.
