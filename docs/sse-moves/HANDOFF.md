# Legacy scalar and packed moves, 18 December 2026

Base integration: `893bec3e17c60690d88ccb53e1192ff903d7dec0`.
Lane: `fix/sse-scalar-moves-20261218`.

Implemented the missing F3 MOVSS, F2 MOVSD and 66 MOVUPD encodings with
0F10/0F11. The diagnostic XMM gate controls them; no SoftFloat dependency or
CPUID change is introduced. Register MOVSS/MOVSD merge the low 4/8 bytes and
preserve the remaining destination XMM bytes. Memory scalar loads clear the
other XMM bytes. Stores touch exactly 4/8/16 bytes; MOVUPD is unaligned.
Both register directions, XMM8–15, ignored REX.W, FS/GS, 67, SIB and RIP
addressing are supported. LOCK delivers #UD after full instruction fetch.
EM or missing OSFXSR raises #UD, then TS raises #NM. x87 pending exceptions
and unmasked MXCSR flags do not turn bit moves into arithmetic operations.

The operands are staged through the existing checked RAM path before any
XMM or memory commit. Genuine noncanonical spans raise #GP/#SS. The existing
64-bit address-space wrap refusal and global #AC exclusion remain explicit
limits; VEX/EVEX and conflicting mandatory-prefix families remain refused.

Validation: 216 real AMD64 register/memory cases compare complete XMM state,
exact scalar widths, upper-lane merging/clearing, reverse register direction,
extended XMM registers, REX.W and unchanged unmasked/sticky MXCSR. Memory
oracles include unaligned addresses and exact ends next to PROT_NONE.
4,369 guest cases cover every register pair, both directions, address forms,
PTE-alias reads, full-width transaction faults, fetch/NX boundaries, LOCK and
EM/OSFXSR/TS priority. Ordinary profile refusal and UBSan pass. Combined
x87/SSE arithmetic profiles use the same test, with the older full SSE
fixture as an integration regression. The coordinator owns ARM and physical
Switch qualification of the combined source freeze.

Full development/build/test logs:
`/workspace/scratch/bbd0941aa1fa/sse-moves-logs/`.
The preceding completed MMX lane's corrected transfer regression also passed:
1,129 guest controls and 181 native AMD64 controls, recorded separately in
`/workspace/scratch/bbd0941aa1fa/mmx-recovery/logs/transfer-compat-02.log`.

Primary instruction reference: Intel SDM Volume 2B, MOVSS/MOVSD/MOVUPD,
https://cdrdv2-public.intel.com/782151/253667-sdm-vol-2b.pdf .
Intel SDM Volume 1, SSE2 data movement:
https://cdrdv2-public.intel.com/843827/253665-sdm-vol-1-dec-24.pdf .

Reproduce the focused test with
`make BUILD_DIR=build-moves build-moves/x64-sse-scalar-moves build-moves/x64-sse-scalar-moves-default`.
Run the two resulting executables. ARM targets have the same names below
`$(BUILD_DIR)/aarch64/` and execute both reference and generated native modes.
