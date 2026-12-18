# Relocated page-fault return: independent review

**Verdict: APPROVE_SOURCE_AND_NARROW_REGRESSION. No actionable defect found in the reviewed delta.**

Base: `5128110fb3f3d89f1292a52490ea6da342bff2ef`. Review scope is the actual source/test diff and the completed narrow host receipts. This reviewer did not edit production or tests, repeat tests, use the laptop, or execute a guest. The only reviewer write is this report.

## Observed problem and evidence boundary

Root reported the S14 physical diagnostic capture at the same BusyBox userspace store as S13: RIP `0x4a9089`, CS `0x33`, SS `0x2b`, `page_fault_active=1`, saved return-frame RSP `0xfffffe0000002fd8`, CR2 `0x5f5f48`, and PF error `0x6` (non-present user write). The captured final-slice counters included one IRET and zero new exception/interrupt entries. The export was reported as 10,223 bytes, SHA256 `3a16aafd462991be7100e1f9bc96cf4c3c2248b81091d27cbed59f74dc141753`; transfer was still being completed when this review was written. These physical values are attributed to root's capture, not to an independent hardware run or raw-archive verification by this reviewer.

The earlier independent source audit is retained in `../page-fault-report/INDEPENDENT_REVIEW.md`. It establishes that the pinned Linux 6.12.117 native entry path copies the frame from TSS.sp0's entry stack to the normal task stack before returning. This occurs without enabled PTI in the pinned configuration. The runner previously cleared its internal active-PF marker only when IRET used the exact original frame address.

## Production correctness

The only production change is the comment and condition in `source/x64_run.c`:

```c
if (cpu->page_fault_active &&
    (frame == cpu->page_fault_return_rsp || (arch.cs & 3u) == 3u)) {
    cpu->page_fault_active = 0;
    cpu->page_fault_return_rsp = 0;
}
```

This remains inside the successful IRET branch, after `skr_x64_interrupt_iretq` has validated and restored the frame. It uses the validated output selector `arch.cs`, not an input selector or a guess from the RIP address.

`skr_x64_interrupt_iretq` continues to require a valid supervisor caller, checked RAM frame, supported return CPL, valid CS/SS and descriptors, allowed RFLAGS, and canonical RIP/RSP. Its errors return before the latch condition. The existing descriptor and page-table publication sequence is unchanged.

The additional CPL3 condition is appropriate for this bounded model: a successful outer return leaves the current supervisor exception context, even when the kernel moved or replaced the return frame. The internal marker is not a guest architectural status bit. Different-frame supervisor returns still retain it, and the original frame comparison still permits same-CPL recovery. No PF delivery, MMU permission, CPU feature, ABI, state layout, or memory mapping has changed. SYSRET and other control transfers are outside this delta.

## Regression review

The new test uses the existing real privilege fixture. It obtains a CPL3 page fault through the actual runner and TSS.RSP0, copies the five IRET qwords without the error-code slot to a separate supervisor stack, and executes the fixture's actual IRET instruction.

| Scenario | Required and tested behavior |
| --- | --- |
| Valid relocated return to CPL3 | Restore user RIP/RSP/selectors/flags; clear both PF fields; preserve original handler-stack bytes and denied leaf. The same still-forbidden user access then enters a fresh PF handler. |
| Valid different-frame return to CPL0 | Retain active marker and original saved frame position. |
| Relocated frame with null CS | Return interrupt fault without IRET retirement or clearing the marker. |
| Missing relocated frame page | Return interrupt fault without IRET retirement or clearing the marker. |

The denial test intentionally keeps the original data-page permissions and sentinel register unchanged. It proves lifecycle recovery rather than masking the fault with a newly allowed access. The existing fault suite retains exact-frame CPL0 recovery and the refusal to recursively deliver a PF while the handler itself faults, including across replay calls. The GDT suite retains descriptor/IRET fault behavior.

`old-regression.json` records strict compilation exit 0 on the old base, followed by exit -6 at the new assertion requiring the active marker to clear. Its test SHA is identical to the fixed-run test. `narrow-regression.json` and its log record strict compilation of the privilege, fault, and GDT targets, then exit 0 for each of the three executables. The displayed executions are USIR on x86-64; this receipt is not an AArch64 or physical validation of the fix. No compiler checks or existing tests were weakened.

## Candidate identities and next acceptance

| File | Independently checked SHA256 |
| --- | --- |
| `source/x64_run.c` | `30a79a5ba7a6a3c8d4e4a61278a0cd856650d8c15b2e59ca6410307021aad6f9` |
| `tests/x64_system_privilege_regression.c` | `8c4b462cf4f53f29f07ea6a5b638a35a10f52bb226fabfa164d5f91bf6c8ceea` |

Actual file hashes match the narrow receipt; `git diff --check` was clean. The source change is ready for the next root-controlled bounded physical run. Passing this review does not assert that the corrected runtime has passed on the Switch or that an interactive guest shell has been reached.
