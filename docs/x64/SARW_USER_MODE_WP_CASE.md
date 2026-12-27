# System-mode SARW: user-mode protection control

This supplement adds the user/supervisor permission control for the [System-mode SARW acceptance matrix](../x64-system-sarw-acceptance.md).

## Required case

| Case | Setup | Required outcome | State that must be checked |
|---|---|---|---|
| User write to read-only user page | CPL 3, present user-accessible PTE, `PTE_WRITE=0`; run once with `CR0.WP=0` and once with `CR0.WP=1` | Present write page fault in both runs | Page-fault error code has Present, Write and User bits set; CR2 identifies the operand; operand bytes, GPRs, RFLAGS/defined mask and RIP remain unchanged |

`CR0.WP` changes supervisor write behavior; it does not grant a user-mode write to a read-only page. The two WP settings are therefore a paired negative control, not two independent expectations.

After the negative runs, set `PTE_WRITE=1` without changing the instruction or guest register state and retry. The retry must commit exactly once, advance RIP once, and update the leaf Accessed/Dirty bits according to the modeled access. Record the repaired PTE and the before/after snapshots independently for each WP setting.

## Evidence requirements

For each run, record:

- exact commit and PR head SHA;
- CPL, CR0.WP, PTE Present/User/Write bits and operand virtual address;
- expected and observed page-fault error code and CR2;
- operand bytes, GPRs, RFLAGS plus defined mask, and RIP before and after;
- retry result and leaf PTE Accessed/Dirty state;
- executable, command, toolchain and workflow URL or log digest.

A host-only result does not establish AArch64/QEMU acceptance or physical Switch qualification.
