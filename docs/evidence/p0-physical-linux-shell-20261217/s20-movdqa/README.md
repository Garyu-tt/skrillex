# S20 observed aligned MOVDQA load

Physical S20 ran source `a11e65a796d6bb9cdf03314fb021ef196047ebff`, passed
the observed memset entry, and stopped at RIP `0x47b99f` with bytes
`66 0f 6f 05 09 6f 12 00`: MOVDQA xmm0, [RIP + 0x126f09]. The effective
source is `0x5a28b0`. It retired 121,356,773 instructions in 29,283 calls,
with 13,434,112 native syncs, raw status 3, and host uptime 10829.24 to
10993.47 seconds (164.23 s). The preserved physical `sample-20.tgz` archive
has SHA256 `f1567006fac20ef0bd4cc9ce35bf5f918e9b1f73fc4727b6b417438b6b92844b`.
Root preserves the complete physical logs separately. The init-script body
and interactive shell were not observed in S20.

## Pinned code and exact scope

BusyBox SHA256 remains
`7ae95c260622412ceba6eb9f45d68f616cdc091a1d71d6c0a08b5875bb2c31dd`.
Read-only extraction of [0x47b780, 0x47bc00), 1152 bytes, produced SHA256
`2752d042524d55316d8113edb6ff1ce30ce7ba43f615f1d5876646ed31f8b892`.
The saved disassembly covers the enclosing function at [0x47b840, 0x47bb90).
Its only SSE forms are this aligned load and the already implemented MOVUPS
store. The exact sixteen-byte constant at 0x5a28b0 is low64 all ones,
high64 zero, with SHA256
`60c69a3e87bf5c4f1e546bec45f262690bcf5494c4ecac2616bf2f731afa152a`.

The test reproduces all sixteen GPRs from the physical stop. In particular,
RDX=1, RCX=0x5eee70 and RSI=0x88 select the following actual sequence:

| Address | Instruction and result |
| --- | --- |
| 0x47b99f | MOVDQA loads the full constant into xmm0 |
| 0x47b9a7 | MOV rax, rdx; SHL rax, 4 gives rax=16 |
| 0x47b9ae | LEA rdi, [rsi+1] gives rdi=0x89 |
| 0x47b9b2 | ADD rax, rcx gives rax=0x5eee80 |
| 0x47b9b5 | Existing MOVUPS stores the constant to [rax] |
| 0x47b9b8 | CMP rdi, 1; JA takes the branch to 0x47b8c8 |

The branch target continues with scalar instructions and helper calls. This
patch adds only the observed 66-prefixed MOVDQA memory load; it does not
guess the helpers' subsequent execution. Register MOVDQA, MOVDQA stores,
REX.W, and unsupported or mixed prefixes remain refused. F3-prefixed
MOVDQU retains its separate unaligned-load behavior.

## Memory and fault behavior

MOVDQA replaces all 128 bits through the established checked RAM staging
path. It retains the diagnostic macro, existing sixteen-byte scratch
capacity, and EM/OSFXSR #UD before TS #NM checks. A canonical address that
is not sixteen-byte aligned produces the existing real #GP(0) frame after
those controls and before operand translation or MMIO. The saved frame
contains zero error code, faulting RIP and RF; the instruction does not
retire or modify XMM. Noncanonical addresses keep the established
fail-closed memory boundary, including implicit SS bases.

Intel's [Volume 1, Table 14-21](https://cdrdv2-public.intel.com/843827/253665-sdm-vol-1-dec-24.pdf)
specifies the sixteen-byte alignment requirement and #GP(0) for MOVDQA.

## Focused validation and review

The exact witness loads from a read-only guest page, sets A without D,
and checks full XMM replacement, other architectural state and source
preservation. Its seven following instructions check the complete memory
image and taken branch. Further cases cover all sixteen XMM destinations,
REX.R/X/B addressing, read-only and missing/user/MMIO/backing boundaries,
control-before-alignment ordering, real #GP(0) frame contents, absent/MMIO
and page-crossing misalignment, noncanonical data/stack operands, truncated
fetches, and default/systemless containment. Earlier S15-S19 regression
cases remain enabled.

Both strict candidate binaries pass. The identical final test, compiled
against all unchanged source/header files from baseline `a11e65a`, fails
with unsupported guest instruction (5), zero retirement, at exact RIP
0x47b99f. Positive and negative receipts include commands, test/binary
hashes and captured output. The shared final test SHA256 is
`5c43d00c21408c40172eb9c72590efe2c122dec1855353c9623c56c540666fbc`.

The independent reviewer checked all 81 materialized baseline files,
re-ran both positive binaries, compared the physical GPR witness and
pinned bytes, and approved the production code and focused tests with no
remaining blocking findings.

These are host USIR results. Native AArch64 execution and the subsequent
physical S21 run remain for the parent hardware workflow; no successful
init-script body, shell or uname is claimed by this patch.
