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

QEMU steps 16 instructions over its local stdio debugger. The first five
boundaries (reset and four retired instructions) are compared to the C
interpreter. Columns show step, IP, EAX, CR0, CS selector, hidden base,
limit and EFLAGS. AF is excluded from comparison after TEST. Other GPRs
are checked for changes relative to each engine's initial state.

The pinned CODE is mapped RX at [0xffc84000, 0x100000000). The reset entry
executes MOV EAX,CR0, TEST AL,1, JZ rel8 (taken), then JMP rel16 at FFFC.
The jump reaches FF10 with paging still off. The next bytes BF 42 50
(MOV DI,5042h) are unsupported. Execution stops before that instruction.
The regression also checks the untaken JZ, a destination outside the CS
limit, a truncated instruction, an alternate CR0 and the final ROM hash.
The paged System runner continues to reject reset CR0.
