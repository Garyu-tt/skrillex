# S17 pointer-list initialization

The physical S17 runtime c0dad320 passed S16 MOVQ/PAND and stopped at RIP
0x4d9897 on `66 48 0f 6e c0`: MOVQ xmm0, rax. Root preserves the physical
sample separately. This folder contains source-regression evidence only.

The pinned BusyBox SHA256 remains
`7ae95c260622412ceba6eb9f45d68f616cdc091a1d71d6c0a08b5875bb2c31dd`.
Read-only extraction of [0x4d9860, 0x4d9a20), 448 bytes, produced SHA256
`343c5578dbbe665bbce4245c03d18b01bf3aa2d4b2f9833523a1c8dfaf28eb1b`.
The saved disassembly identifies an actual repeated pointer-list initializer:

| RIP | Instruction |
| --- | --- |
| 0x4d9897 | MOVQ xmm0, rax |
| 0x4d98a3 | PUNPCKLQDQ xmm0, xmm0 |
| 0x4d98a7 | MOVUPS [0x5f4960], xmm0 |
| 0x4d98ae / 0x4d98ba / 0x4d98be | Same sequence for 0x5f4950 |
| 0x4d98c5 / 0x4d98ca / 0x4d98ce | Same sequence for 0x5f4940 |

Only three diagnostic forms are added: 66 REX.W 0F 6E with a GPR source,
66 0F 6C with a register source, and unprefixed 0F 11 with a memory destination.
MOVQ copies the complete 64-bit GPR and clears the high XMM half. PUNPCKLQDQ
uses old low halves from both XMM operands, including self-aliases. MOVUPS
performs an unaligned 16-byte RAM store through the existing complete-span
permission check and deferred commit; it does not introduce an aligned-store
exception rule. REX.W memory MOVQ and other REX.W forms, memory unpack,
register MOVUPS, MOVUPD/MOVSS/MOVSD and unsupported prefixes stay unavailable.

The regression reproduces the exact S17 instruction at its real RIP followed
by the exact ten-instruction remainder through 0x4d98d5. All three resulting
16-byte list heads contain the expected self-pointer twice. Other checks cover
all 16x16 GPR/XMM pairs, upper-half clearing, old-source unpack semantics,
16-byte cross-page writes and partial-write refusal, MMIO refusal, control
fault ordering, truncated fetches, and default/systemless refusal. Existing
S15/S16 cases remain passing. The same test compiled against c0dad320 fails
with UNSUPPORTED_GUEST at 0x4d9897 before retirement; the candidate's strict
host diagnostic and default-profile builds pass. Receipts include exact hashes.
An independent source reviewer approved these changes with no blocking defect.

CPUID feature advertisement, guest inputs, budgets and device admission are
unchanged. No native AArch64 or physical success is claimed by this commit;
root must perform the subsequent real Switch sample.
