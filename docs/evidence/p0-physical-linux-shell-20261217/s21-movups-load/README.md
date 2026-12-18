# S21 observed MOVUPS load and 64-byte copy

Physical S21 ran source `e4d1e19e37df77f501d615cb795ee9dd4d0c847a`, passed
the previous MOVDQA blocker, and stopped at RIP `0x41619d` with bytes
`0f 10 06`: MOVUPS xmm0, [rsi]. RSI was `0x5e5660`, RDI `0x38661378`,
RDX `0x40` and RAX `0x386613b8`. It retired 121,362,601 instructions in
29,283 calls, with 13,436,233 native syncs, raw status 3, and host uptime
11503.56 to 11667.16 seconds (163.60 s). The preserved physical
`sample-21.tgz` archive has SHA256
`b7f9ec67a8e50ecf7b6cb4f3dbf06ea2e65a3c956c86d363707044ce70684847`.
Root preserves the complete physical logs separately. The init-script body
and interactive shell were not observed in S21.

## Pinned branch and implementation scope

BusyBox SHA256 remains
`7ae95c260622412ceba6eb9f45d68f616cdc091a1d71d6c0a08b5875bb2c31dd`.
Read-only extraction of [0x416140, 0x416480), 832 bytes, produced SHA256
`216bc8d42602295d4b0b029ba85ad6fe2264de0721fad926a148df1bb518b73f`.
The exact 288-byte test fixture [0x416180, 0x4162a0) has SHA256
`00eaa7a50a8767501824416b55fffd09580964a86012c89f293925f2fe8aba6f`.
The saved disassembly identifies the complete branch selected by the
physical length of 64:

| Address | Selected operation |
| --- | --- |
| 0x41619d | Load first sixteen bytes into xmm0 |
| 0x4161a0 | Compare length with 32; JA takes 0x41628d |
| 0x41628d | Compare length with 128; longer branch is not taken |
| 0x416296 | Load source+16 into xmm1 |
| 0x41629a | Compare length with 64; JBE takes 0x416261 |
| 0x416261 | Load source+48 into xmm2 and source+32 into xmm3 |
| 0x41626b | Existing MOVUPS stores the four chunks to destination |
| 0x41627c | RET |

All four loads precede any store. Only unprefixed 0F 10 with a memory source
is new; every store and scalar instruction on this branch is already
supported. RAX stays at the physically recorded destination+64 value.
This patch does not claim coverage of the longer-copy branches or alternate
entry points.

The load replaces all 128 bits through the existing sixteen-byte checked
RAM staging path. It permits unaligned addresses and page crossing, while
retaining the diagnostic macro, existing EM/OSFXSR #UD before TS #NM checks,
and the closed boundary for noncanonical or non-RAM operands. Register
MOVUPS, other mandatory prefixes, REX.W and unsupported address/segment/LOCK
prefixes remain refused. MOVAPS/MOVDQA alignment checks are unchanged.

## Focused validation

The exact witness starts at the physical fault RIP using all sixteen GPRs
from the stop log. Its fixture explicitly maps the destination's distinct
page-directory region and the high stack address. The source payload and
caller return sentinel are synthetic test values: physical source bytes
and the return address were not logged. The read-only source acquires A
without D; the first load preserves every other XMM and architectural state.
The fourteen remaining instructions complete the selected branch, preserve
RAX and the other GPRs except the RET stack increment, and copy exactly 64
bytes with no surrounding memory changes.

Seven additional calls use the same length-64 branch with aligned,
unaligned, source/destination page-crossing, forward/backward overlap and
identical operands. Each reaches the deliberate return sentinel with the
expected instruction count and complete memory image. Further cases cover
all sixteen XMM destinations, REX.R/X/B addressing, unaligned sixteen-byte
cross-page reads, read-only and missing/user/MMIO/backing boundaries,
control-before-access ordering, noncanonical operands, truncated fetches,
and default/systemless containment. Earlier S15-S20 cases remain enabled.

Both strict candidate binaries pass. The identical final test compiled
against all unchanged source/header files from baseline `e4d1e19` fails
with unsupported guest instruction (5), zero retirement, at exact RIP
0x41619d. Positive and negative receipts include the commands, test/binary
hashes and captured output. Their shared test SHA256 is
`80eb6195ed8edc9ef1955c0ab064ab8e1d5fe1d1817dd9fa2742394d8df63e71`.

The independent reviewer re-ran both positive binaries, verified all 81
materialized baseline files, compared the fixture with the pinned code and
all sixteen GPRs with the physical archive, and approved the production
code and focused tests with no remaining blocking findings.

These are host USIR results. Native AArch64 execution and the subsequent
physical S22 run remain for the parent hardware workflow; no successful
init-script body, shell or uname is claimed by this patch.
