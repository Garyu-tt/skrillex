# OVMF x64 handoff rejection

Run on Linux with Python 3 (assertions enabled), a C11 compiler and qemu-system-x86_64. Supply the official Debian OVMF_CODE_4M.secboot.fd matching the SHA-256 in check.py and the packaged blank OVMF_VARS_4M.fd. QEMU uses TCG, no NIC, and a temporary copy of the template.

From this directory, with MMU pointing to a clean checkout of PR 14:

```sh
test "$(git -C "$MMU" rev-parse HEAD)" = 7adb8ae40f0e3a1c6ee3c6af399c724e61091e27 || exit 1
cc -std=c11 -pedantic -Wall -Wextra -Werror -I"$MMU/include" reject.c "$MMU/source/x64_cpuid.c" "$MMU/source/x64_mmu.c" "$MMU/source/machine.c" -o /tmp/ovmf-handoff-negative
python3 check.py "$CODE" "$VARS" /tmp/ovmf-handoff-negative
```

After the firmware far jump, QEMU reports CS64 at 0038:fffff773, CR0=80000033, CR3=800000, CR4=660 and EFER=500. The active walk uses entries at 800000, 801018 and 805ff8 and resolves the first two bytes to TEST EBX,EBX. The host reads the six identity-mapped table pages while QEMU is stopped. The test stages CR0 and CR3, checks atomic CR4 rejection, then passes the exact rejected CR4 directly to the A/D-updating walker as a second guard test. Both return INVALID_CONFIG. Published configuration and all 24576 table bytes compare equal. Publication is a test-side transaction around existing MMU APIs. No firmware instruction runs in Skrillex in this test.

The diagnostic queries the pinned System CPUID. Leaf 1 advertises MSR, PAE, PGE and CMOV. The extended leaf advertises LM and SYSCALL, with NX and 1 GiB pages conditional. The System uses a prepared long-mode EFER, checked CR loads, a four-level walk and transactional gate/stack entry. The original checkpoint requires MCE, OSFXSR and OSXMMEXCPT. Their corresponding CPUID bits are absent. The mapping-only fixture separately probes the captured tables at the entry and at 4 GiB. Neither diagnostic publishes a CPU or executes a guest instruction.

| Component | Evidence and outstanding integration |
| --- | --- |
| #59 | One synthetic bank-0 event and MCG_STATUS/MCIP, with vector 18 and nested shutdown. Guest RDMSR measured in QEMU. No System MCA capability or complete bank MSR interface. |
| #61 | REX.W FX64 save/restore using [RDI], two guest pages and staged A/D. No general OSFXSR decoder or feature contract. |
| #62 | Enabled unmasked DIVSS zero divide uses vector 19 and the System gate primitive in an isolated profile. Native SIGFPE reference. Disabled branch and general SSE arithmetic remain open. |

MAPPED describes one successful page walk only. The feature checks and MMU validation are necessary conditions for this diagnostic; neither result authorizes execution.
