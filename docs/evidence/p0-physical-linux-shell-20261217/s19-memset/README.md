# S19 observed memset entry

Physical S19 ran source `50553085575da5f8faff2bdaec6d87030d1ad785` and passed
the previous MOVDQU blocker. It stopped at RIP `0x4189a7`, beginning with
`66 0f 60 c0 66 0f 61 c0 66 0f 70 c0 00`: PUNPCKLBW, PUNPCKLWD and PSHUFD.
It retired 121,354,899 instructions in 29,279 calls, with 13,433,309 native
syncs, raw status 3, and host uptime 10024.20 to 10189.36 seconds (165.16 s).
The preserved physical `sample-19.tgz` archive has SHA256
`480dc987a77d5f41e1b302a9914304c66ad755b626e4db0524f83d5de91475c4`.
Root preserves the complete physical logs separately. The init-script body
and interactive shell were not observed in S19.

## Pinned routine and scope

BusyBox SHA256 remains
`7ae95c260622412ceba6eb9f45d68f616cdc091a1d71d6c0a08b5875bb2c31dd`.
Read-only extraction of [0x418980, 0x418d00), 896 bytes, produced SHA256
`5ea64e94a087035c9ed5013167e8ec3d3fa5114217aaaaa7e38595080768a09d`.
The exact 345-byte test fixture [0x4189a0, 0x418af9) has SHA256
`976633bf6392260ccbee71efee11fbe7d761f067336a30f63d5ea22c3939ae88`.

The primary entry at 0x4189a0 broadcasts the low input byte, then branches
on the requested length in RDX:

| Length | Reachable code and transfers |
| --- | --- |
| 0-15 | 0x418ac0: MOVQ rsi, xmm0, then scalar stores |
| 16-32 | 0x4189c8: two potentially overlapping MOVUPS stores |
| 33-64 | 0x418a49 / 0x418a30: first and last pairs of MOVUPS stores |
| 65-128 | 0x418a59 / 0x418a98: first and last groups of MOVUPS stores |
| Above 128 | 0x418a80: aligned MOVAPS loop, then MOVUPS tail |

The physical stop report did not retain RDX, so the actual next length branch
is unknown. This patch implements the missing forms for all paths reachable
from this observed entry. The alternate entry at 0x418a00 has additional
threshold checks leading to REP STOS and MOVNTDQ; the primary entry bypasses
those branches. MOVNTDQ and other unobserved SSE families are not added.

The added diagnostic forms are register PUNPCKLBW/PUNPCKLWD, register PSHUFD
with an immediate byte, 66 REX.W 0F 7E with a GPR destination, and unprefixed
MOVAPS with a memory destination. The unpack operations interleave old low
halves by byte/word, and PSHUFD selects each output dword from the old source.
Both use a temporary for self-aliasing. MOVQ extracts the low 64 bits without
changing XMM; an RSP destination updates the architectural stack register.
MOVAPS stores all sixteen bytes through the established checked RAM path.

## Fault and admission boundaries

All new forms retain the diagnostic macro and existing EM/OSFXSR #UD before
TS #NM checks. Memory unpack/shuffle, reverse MOVD, reverse memory MOVQ,
MOVAPS register/load forms and unsupported prefixes remain refused. CPUID
advertisement, budgets and device admission are unchanged.

For a canonical, misaligned MOVAPS address, the diagnostic exception helper
now delivers real #GP(0): a zero error code, faulting RIP and RF in the saved
frame, with no retirement of the store. This check occurs after SIMD controls
and before operand translation or MMIO. The existing #UD/#NM frames still
have no error code. Noncanonical addresses keep the established fail-closed
memory boundary, including implicit SS bases; this patch does not invent a
segment-insensitive #GP for a case that may require #SS.

Reference cross-checks used Intel's [instruction reference, Volume 2](https://cdrdv2-public.intel.com/782156/325383-sdm-vol-2abcd.pdf)
for the unpack/MOVD-MOVQ families and [Volume 1, Table 14-21](https://cdrdv2-public.intel.com/843827/253665-sdm-vol-1-dec-24.pdf)
for the 16-byte alignment requirement and #GP(0).

## Focused validation

The exact S19 instruction is tested at its real RIP before the following
unpack and shuffle complete the broadcast. The full pinned primary routine
then runs 324 cases: 27 lengths from 0 to 4097, four destination offsets
including a page boundary, and three fill bytes. Each call returns to a
deliberate UD2 sentinel; the test checks that exact return address, RAX,
RSP and the complete memory image, including bytes outside the destination.

Other cases cover all 16x16 register pairs for the new unpack and MOVQ
extraction forms, every PSHUFD immediate with alias/nonalias sources,
aligned store permissions/MMIO/backing failures, #GP frame contents and
priority over absent/MMIO/cross-page operands, no partial writes or operand
A/D changes, control faults, noncanonical data/stack operands, truncated
instruction fetches, and default/systemless containment. S15-S18 tests
remain passing, including staged 16-byte capacity and cross-page transfers.

Both strict candidate builds pass. The identical final test compiled against
the complete unchanged `5055308` source/header archive fails with
UNSUPPORTED_GUEST at 0x4189a7 before retirement. The positive and negative
receipts record exact commands, test/binary hashes and outputs. Independent
review covers the production code, exception frames and focused tests.

These are host USIR results. Native AArch64 execution and a successful
physical S20 run remain for the parent hardware workflow; no shell or uname
success is claimed here.
