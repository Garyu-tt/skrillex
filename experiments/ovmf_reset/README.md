# Debian OVMF reset boundary on #14

Baseline 7adb8ae40f0e3a1c6ee3c6af399c724e61091e27. The Debian trixie
signed Release authenticates the amd64 Packages index, whose entry for ovmf
2025.02-8+deb13u1 pins the package SHA-256 to
78e0d54df11fc77406cb7a0bc9a39e5bca6d1cbe06556b91d9a73491c52decdf.
Use OVMF_CODE_4M.secboot.fd from that package and its blank OVMF_VARS_4M.fd
template for the QEMU reference. The CODE digest is pinned in both tools.

From the repository root on Linux:

    cc -std=c11 -Wall -Wextra -Werror -pedantic -Iinclude experiments/ovmf_reset/fetch.c source/machine.c source/x64_mmu.c -lcrypto -o /tmp/ovmf-reset-fetch
    /tmp/ovmf-reset-fetch "$CODE"
    python3 experiments/ovmf_reset/qemu_trace.py "$CODE" "$VARS" /tmp/ovmf-reset-fetch

The QEMU comparison covers reset and all 16 retired instructions through
F000:FEA4. Each boundary records IP, CR0, CS and DS (selector, cached base
and limit), EFLAGS, eight GPRs, GDTR base and limit, and the next three ROM bytes. AF is excluded
after TEST because its value is architecturally undefined.

The RX CODE window is [0xffc84000, 0x100000000). From FF10 the block
loads DI, follows relative branches, copies EAX to ESP, clears IF, loads
DS from BX and sets BX to FEC8. LGDT at FE99 reads the six-byte CS:[BX] operand at FFFFFEC8. Both
engines reach FE9E with GDTR base FFFFFED0 and limit 003F. MOV EAX,23h
then reaches FEA4. The interpreter stops before MOV CR0,EAX. Paging remains off. The regression checks ROM
boundaries and digest, register-width preservation, CLI, the untaken JZ,
a truncated instruction and rejection of reset CR0 by the paged System.
