# S16 MOVQ load and neighboring PAND

The physical S16 run of local runtime b968aae passed S15 MOVD and stopped
2,308 instructions later at RIP 0x4a8585 on `f3 0f 7e 05 9b c4 14 00`.
Root preserves the complete physical run separately; this folder records the
focused compatibility change and host tests, not a successful physical boot.

Read-only extraction of the pinned BusyBox ELF verified its SHA256
`7ae95c260622412ceba6eb9f45d68f616cdc091a1d71d6c0a08b5875bb2c31dd`.
The 704-byte virtual-address range [0x4a8540, 0x4a8800) has SHA256
`f4de574fc472da49a0f68d0dc2bb80336e7b75136808e3d12f7f2fbbdfd4bbe6`;
its disassembly is saved here. The straight-line startup sequence contains:

| RIP | Instruction | Operand |
| --- | --- | --- |
| 0x4a8585 | MOVQ xmm0, m64 | [0x5f4a28] |
| 0x4a858f | MOVQ xmm1, m64 | [0x5a4060] |
| 0x4a85ad | PAND xmm0, xmm1 | 66 0f db c1 |
| 0x4a85c8 | MOVQ m64, xmm0 | [0x5f4a28], already supported |

Only diagnostic F3 0F 7E MOVQ loads/register copies and 66 0F DB register PAND
are added. F3 handling precedes the generic repeat refusal in a closed branch
that accepts only 0F 7E; other F3 system instructions do not become accepted.
MOVQ copies the low 64 bits and clears the high 64 bits. PAND handles all 128
bits and preserves flags and other registers. PAND memory, REX.W and unsupported
prefix variants remain rejected. Existing CR0/CR4 fault ordering, CPL-aware
staged RAM transactions and no-MMIO constraints apply to these new forms.

The regression reproduces both exact MOVQ loads at their actual RIP/target
addresses, the actual register PAND and subsequent store. It additionally covers
all 16x16 register pairs including aliases, control-fault priority and frames,
8-byte cross-page failures without partial writes/A-D changes, noncanonical
addresses, truncation, systemless and default-profile refusal, and mandatory
prefix isolation. The old baseline b968aae compiles this same test and fails
with UNSUPPORTED_GUEST at 0x4a8585. The candidate passes diagnostic and default
host USIR tests. See `old-negative.json` and `candidate.json` for exact hashes.

No instruction-budget bypass, guest image edit, CPUID capability expansion,
physical deployment or firmware slot change is part of this source change.
