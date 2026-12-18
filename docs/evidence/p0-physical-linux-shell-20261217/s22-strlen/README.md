# S22 observed first-block strlen path

Physical S22 ran source `84663f7f7035756de939ad434261ad41e9c4d1b2`, passed
the 64-byte copy, and stopped at RIP `0x4bd2b0` with bytes
`66 0f ef c0 66 0f ef c9 66 0f ef d2 66 0f ef`: the PXOR initialization
sequence in strlen. It retired 121,391,020 instructions in 29,287 calls,
with 13,446,911 native syncs, raw status 3, and host uptime 12189.57 to
12355.88 seconds (166.31 s). The preserved physical `sample-22.tgz` archive
has SHA256 `2f2fbf03c35083d3e660c083bd7c76126e03431fb30cbab35a53df59cbbfb953`.
Root preserves the complete physical logs separately. The init-script body
and interactive shell were not observed in S22.

## Exact input and selected branch

BusyBox SHA256 remains
`7ae95c260622412ceba6eb9f45d68f616cdc091a1d71d6c0a08b5875bb2c31dd`.
The extracted [0x4bd280, 0x4bd680) code window has SHA256
`92cb902752eefe859e568df00be2c9e2f1d01a9ddea2393e4308cd02d71c3e97`.
The saved disassembly covers the complete strlen routine, ending with RET
at 0x4bd44b. The exact 58-byte first-block fixture [0x4bd2b0, 0x4bd2ea) has
SHA256 `c21d7ef596afc20ed5771578b9b113440f2561456c2b1ec0d76b657eea853e5f`.

Physical RDI, RSI and R14 all point to `0x5bd759`. In the pinned ELF this
address is in a read-only PT_LOAD segment, and its sixteen bytes are:

```text
00 08 04 00 62 61 64 20 62 79 74 65 20 63 6f 75
```

The source begins with NUL. The exact input bytes, surrounding 128-byte
window, hashes and segment metadata are retained in `pinned-input.json`.
These are pinned ELF bytes, not a direct capture of physical guest memory.

| Address | Selected operation |
| --- | --- |
| 0x4bd2b0 | Four PXOR instructions clear xmm0 through xmm3 |
| 0x4bd2c0 | Copy the pointer and check its page offset, 0x759 |
| 0x4bd2d4 | Near-page-end branch is not taken |
| 0x4bd2d6 | Existing MOVDQU loads the first sixteen bytes |
| 0x4bd2da | Register PCMPEQB compares the bytes with zero |
| 0x4bd2de | PMOVMSKB produces mask 9, with bits 0 and 3 set |
| 0x4bd2e2 | TEST finds a nonzero mask; long-string branch is not taken |
| 0x4bd2e6 | Existing BSF returns zero; RET reaches the caller |

## Narrow implementation

Only register PXOR, register PCMPEQB and PMOVMSKB from XMM to a 32-bit GPR
are added. PXOR processes all 128 bits; PCMPEQB produces 0xff or zero for
each equal or unequal byte, including self-aliasing. PMOVMSKB places each
byte's high bit at the corresponding low sixteen bits of its destination,
clears the remaining GPR bits and synchronizes architectural RSP for ESP.
All three preserve flags and the other floating-point state.

The existing diagnostic macro and EM/OSFXSR #UD before TS #NM checks remain
in effect. Memory PXOR/PCMPEQB, PMINUB, REX.W and unsupported prefixes stay
outside the admitted subset. The near-page-end and long-string branches
are not claimed as supported by this patch.

## Validation and review

The exact witness uses all sixteen physical GPRs, the pinned source bytes,
a read-only source mapping and an explicitly mapped high stack. The first
PXOR preserves other state. The remaining fifteen instructions return zero,
leave the expected mask in RDX and preserve the source and unrelated state.
Only the sixteen GPRs were physically captured; source bytes come from the
pinned ELF. The return sentinel, initial flags/XMM values and paging layout
are synthetic test state. Another 48 calls cover every
first-block terminator position at aligned, unaligned and last-admitted
page offsets. All reach the exact return sentinel and expected length.

Register tests cover all 16x16 pairs for the three forms, self-aliasing,
mixed byte comparisons, high registers, every mask bit, empty/full and
alternating masks, upper GPR clearing and ESP synchronization. Control,
prefix, truncated-fetch, default and systemless gates are included; earlier
S15-S21 witnesses and transactional memory tests remain enabled.

Both strict candidate binaries pass. The identical final test compiled
against all unchanged source/header files from baseline `84663f7` fails
with unsupported guest instruction (5), zero retirement, at exact RIP
0x4bd2b0. Positive and negative receipts include commands, test/binary hashes
and captured output. Their shared test SHA256 is
`ef4992aafe61c00b2851e245fa3029331a9d2c31bb01e3c5d31ee59eb5b3bf2e`.

The independent reviewer re-ran both positive binaries, verified all 81
materialized baseline files, compared the exact routine/input bytes and
the physical GPRs, and approved the production code and focused tests
with no remaining blocking findings.

These are host USIR results. Native AArch64 execution and the subsequent
physical S23 run remain for the parent hardware workflow; no successful
init-script body, shell or uname is claimed by this patch.
