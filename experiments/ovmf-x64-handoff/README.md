# OVMF x64 handoff rejection

Run on Linux with Python 3 (assertions enabled), a C11 compiler and qemu-system-x86_64. Supply the official Debian OVMF_CODE_4M.secboot.fd matching the SHA-256 in check.py and the packaged blank OVMF_VARS_4M.fd. QEMU uses TCG, no NIC, and a temporary copy of the template.

From this directory, with MMU pointing to a clean checkout of PR 14:

```sh
test "$(git -C "$MMU" rev-parse HEAD)" = 7adb8ae40f0e3a1c6ee3c6af399c724e61091e27 || exit 1
cc -std=c11 -pedantic -Wall -Wextra -Werror -I"$MMU/include" reject.c "$MMU/source/x64_mmu.c" "$MMU/source/machine.c" -o /tmp/ovmf-handoff-negative
python3 check.py "$CODE" "$VARS" /tmp/ovmf-handoff-negative
```

After the firmware far jump, QEMU reports CS64 at 0038:fffff773, CR0=80000033, CR3=800000, CR4=660 and EFER=500. The active walk uses entries at 800000, 801018 and 805ff8 and resolves the first two bytes to TEST EBX,EBX. The host reads the six identity-mapped table pages while QEMU is stopped. The test stages CR0 and CR3, checks atomic CR4 rejection, then passes the exact rejected CR4 directly to the A/D-updating walker as a second guard test. Both return INVALID_CONFIG. Published configuration and all 24576 table bytes compare equal. Publication is a test-side transaction around existing MMU APIs. No firmware instruction runs in Skrillex in this test.
