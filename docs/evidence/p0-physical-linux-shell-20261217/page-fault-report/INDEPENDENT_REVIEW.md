# S13 page-fault diagnostics: independent review

**Verdict: APPROVE_SOURCE_AND_NARROW_FORMATTER_TEST.** The reviewed change adds captured-state diagnostics after a hosted replay stop. It does not repair or relax page-fault handling. No guest, AArch64, QEMU, laptop or physical execution was performed by this reviewer; the author ran only the recorded formatter test and replay translation-unit syntax check. No broad suite was repeated.

## Reviewed change and evidence

Base: `a0a10b5bf6bcd3138bc64c3500aa3c5b2ca826be`. The actual diff adds `replay_fault_report.h`, one post-stop call in `replay.c`, the narrow test, and Make dependencies/host and AArch64 test targets. There are no changes to `source/`, CPU features, MMU or interrupt semantics.

| File | SHA256 independently read from the local candidate |
| --- | --- |
| `tools/linux/replay_fault_report.h` | `5b58f7eb62a9061822a6e4a98cb048f4ebaab2a8b7e20ffa8132204da920a2da` |
| `tools/linux/replay.c` | `b8798271b405d423b169009483538a20a05d1ab140d5892b6cdb6e542227367f` |
| `tests/linux_replay_fault_report.c` | `f94ce95469603ccf39834d5deb03abcc7fff32a03628c53b2aefb04539069284` |
| `Makefile` | `9cfe68aee23c2eed3c75742c3078bf0fb20e32b53563c887f786a7192cf8e016` |

The formatter uses only const captured structures and `fprintf`. It performs no guest walk, RAM read, MMIO or state mutation. It preserves full 64-bit addresses and reports CS/SS/RSP, the active-PF marker and saved frame position, CR2/CR3/CR4, WP/NX/CR0 controls, access error and page-table address, IDT/GDT/TR metadata, and the independent interrupt result. The latter is explicitly labeled **raw last interrupt**; the counters are explicitly **final-slice**, not whole-run totals. A zero interrupt status is not evidence that the final fault attempted or completed delivery. Error-code validity means the corresponding captured MMU status is a page fault; it does not assert freshness of a record left by an earlier operation in that slice.

`narrow-regression.json` and `narrow-regression.log` were read. They record strict compilation exit 0, formatter execution exit 0, and strict `-fsyntax-only` compilation of the actual `replay.c` with the diagnostic flags exit 0. The test uses distinct synthetic main-access and interrupt-access values, checks full-width fields and status filtering, and compares the state/result structures byte-for-byte before and after reporting. The recorded file hashes match the actual candidate. `git diff --check` was clean.

## Independent Skrillex control-flow audit

These are source facts at the reviewed base, not a reconstruction of an unrecorded hardware trace:

- `source/x64_run.c:367–379`: a paging failure becomes `SKR_X64_RUN_PAGE_FAULT` through `report_access_fault`.
- `source/x64_run.c:2496–2506,2705–2708`: an ordinary failed MOV data access in system mode reaches `deliver_page_fault`.
- `source/x64_run.c:572–590`: that helper updates CR2 first. If `page_fault_active` is already set, it returns `PAGE_FAULT` without another delivery attempt. IDT/GDT/TSS/frame-entry failure instead returns `INTERRUPT_FAULT`. Successful entry sets the flag and saves the frame position after the error-code slot.
- `source/x64_run.c:1403–1428`: a successful IRET clears the flag only when the current frame RSP exactly equals the saved `page_fault_return_rsp`.
- `source/x64_run.c:2289–2290,2725–2726`: both fields survive replay slice boundaries.
- `source/x64_interrupt.c:388–518`: CPL3 entry selects TSS.RSP0 unless an IST is selected; IDT, GDT, TSS and destination-frame accesses are staged and checked before publication.

Consequently, a stale active marker is a strong explanation of the reported S13 stop class. **The physical values of the flag, selectors and saved frame have not yet been captured by this patch.** The diagnostics are intended to distinguish the actual state before any architectural correction. Clearing the guard unconditionally, eagerly mapping the guest page, or changing Linux is not part of this approval.

## Pinned Linux source: frame relocation exists without PTI

Read-only inspection used the existing authenticated Linux 6.12.117 tree at:

`/srv/mirbi/memory/projects/exoboot-skrillex-b130-20261217-cab492/p0-tiny-linux-6.12.117/`

The source files below are relative to its `linux-source-6.12/` directory. Hashes were independently obtained with a read-only `sha256sum` command; no files or configuration were changed.

| File | SHA256 |
| --- | --- |
| `build-1/.config` (relative to the project directory) | `2950548ec391eadca3bfcc1cb25df50b94761264289ed6203427626b63b5bc81` |
| `arch/x86/entry/entry_64.S` | `e40eaff14e50a356fb6ca0d74c29487476662003725e58853af7418895c83370` |
| `arch/x86/kernel/traps.c` | `be99f80c81ece88ea0568c7f5dceb105f99cb17741ce7cdc4ddd5356118e690b` |
| `arch/x86/include/asm/switch_to.h` | `a40b30f923d8634ac1c618af6b10dd362e17b82e7072cc81ff1ab2aa3cd5f197` |
| `arch/x86/kernel/cpu/common.c` | `ae95e5750aebd5c7d3d2222825dbeaeb9c58bc5d611a488345c16383f4a925c0` |

The mechanism is specific:

1. `common.c:2355–2360` initializes TSS.sp0 to the entry trampoline stack. `switch_to.h:67–76` keeps it constant in the native 64-bit path; the thread-stack override shown there is for Xen PV.
2. `entry_64.S:298–299` calls `error_entry` and adopts its returned stack pointer. The CPL3 path at `1012–1028` reaches `sync_regs`.
3. `traps.c:878–883` copies the complete `pt_regs` to `current_top_of_stack() - 1` when the source differs, then returns that normal task-stack location.
4. The native return path at `entry_64.S:559–580` restores registers and skips `orig_ax` from that task stack; the actual `iretq` is at line 659. `error_return:1094–1099` selects the userspace return path according to the saved CS.

The pinned config has `CONFIG_CPU_MITIGATIONS` disabled at line 349 and `CONFIG_X86_FRED` disabled at line 247; it does not enable `CONFIG_MITIGATION_PAGE_TABLE_ISOLATION`. The explicit PTI return-frame copy at `entry_64.S:582–617` is therefore **not** the enabled mechanism to claim for this candidate. The earlier unconditional native user-entry copy to the task stack still gives a concrete reason why a valid IRET can use a different frame address from the hardware-entry frame tracked by Skrillex.

This establishes a source-supported hypothesis, not proof of the particular prior fault or return in S13. `physical-s13-decode.json` records the separately attributed BusyBox store and physical stop; the next diagnostic capture must supply the actual PF/state values. Interactive guest acceptance remains pending.
