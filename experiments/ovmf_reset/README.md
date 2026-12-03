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
    python3 experiments/ovmf_reset/qemu_trace.py "$CODE" "$VARS"

The QEMU output columns are phase, EIP, EAX, CR0, CS selector, hidden CS base
and CS limit. A paused single-vCPU TCG guest executes one step through a local
stdio debugger. It has no disk or NIC and gets a temporary copy of VARS.

The physical-bus test maps only the exact CODE file RX at [0xffc84000,
0x100000000). It checks denied writes and unmapped neighboring addresses.
Using the reference reset address, it fetches 16 bytes through SkrMachine.
The first instruction is MOV EAX,CR0. The current MMU rejects reset CR0
because its paged System profile requires PE, NE and PG. There is no reset
CS hidden-base fetch in that executor. The separate reset interpreter retires the unprefixed MOV r32,CR0 using the
physical bus and CS cache limit. Both QEMU and the reset experiment reach
IP=0xfff3 with EAX=0x60000010. The reset experiment stops before A8 01
(TEST AL,1); the SHA-256 of the mapped ROM still matches. The host regression
also checks a truncated CS limit, protected-mode rejection, and a different
CR0 value using the same ROM. No other reset instruction is implemented.
