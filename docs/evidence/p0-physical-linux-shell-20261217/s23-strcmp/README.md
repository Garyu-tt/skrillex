# S23 observed strcmp loads and inferred vDSO-name path

The auxiliary reference run of source
`1cebe8407e3f1204cdeeb6f814ac36cb652c5bdc` first exposed RIP `0x4b9fe6`.
Physical S23 subsequently confirmed the same RIP, instruction bytes,
instruction/call counters and all sixteen GPRs. The bytes begin
`66 0f 12 0f 66 0f 12 16 66 0f 16 4f 08`: paired MOVLPD/MOVHPD loads.
Physical execution retired 121,403,310 instructions in 29,288 calls, with
13,450,508 native syncs, raw status 3, and host uptime 13043.37 to 13210.10
seconds (166.73 s). The preserved physical `sample-23.tgz` archive has
SHA256 `2a53b62b0bc5734f6144dd5b0c9baa231ff27f68366a59b25aba730089bf07f1`.
Root preserves the complete physical logs separately. The init-script body
and interactive shell were not observed in S23.

## Input provenance and branch selection

BusyBox SHA256 remains
`7ae95c260622412ceba6eb9f45d68f616cdc091a1d71d6c0a08b5875bb2c31dd`.
The extracted [0x4b9fc0, 0x4bb540) code window has SHA256
`0417f74b6374ce186d6a019ebc674fffb255bae9a968693e14c56e10666ecef7`.
The saved disassembly covers the enclosing strcmp implementation from
0x4b9fd0 through its returns at 0x4bb3ee/0x4bb3f1.

The physical/reference stop has RSI=`0x5be945`, RDI=`0x7f2cb8e88341`,
RAX=1 and RCX=5. The static RSI operand is the read-only BusyBox string
`__vdso_clock_gettime`, length 20. The dynamic RDI operand was not captured.
Its expected contents are reconstructed from the pinned kernel artifacts:
both independent kernel builds contain identical `vdso64.so`, SHA256
`03a0b48dda82eb3a5c5a0f2f31d7083ec60a8524ff477fef61799c7090c84160`.
The generated `vdso-image-64.c` embeds those exact 5200 bytes in its
8192-byte array. At ELF offset 0x341, that image contains the same string.

Mapping that image at the inferred runtime base `0x7f2cb8e88000` explains
the observed RDI. This remains an artifact-derived mapping inference,
not evidence that the physical operand bytes were read. The source paths,
complete source windows, hashes and signed jump-table entry are preserved
in `pinned-inputs.json`. The test labels initial flags/XMM values, paging
and the return sentinel as synthetic state; its sixteen GPRs come from
the physical stop.

With these reconstructed operands, the complete selected path is:

| Code | Result |
| --- | --- |
| 0x4b9fe6 | MOVLPD/MOVHPD load the first sixteen bytes of each name |
| 0x4b9ff8 | PXOR/PCMPEQB/PSUBB/PMOVMSKB establish an equal, nonzero block |
| 0x4ba018 | Advance both pointers and align them down to sixteen bytes |
| 0x4ba030 | Alignment offsets 1 and 5 select jump-table entry 11 |
| 0x4baec0 | Existing aligned loads and PSLLDQ by four bytes align the tails |
| 0x4baed5 | Comparison/mask operations find the common terminating NUL |
| 0x4bb3c5 | Adjust pointers, locate the differing/zero byte, and return zero |

The exact table slot at 0x5a8afc contains `f0 23 f1 ff`; its signed offset
from table base 0x5a8ad0 selects 0x4baec0. The inferred equal-name case
returns after 49 instructions and does not enter the later vector loops.

## Narrow implementation and fault behavior

This patch adds only 66-prefixed MOVLPD/MOVHPD memory loads, register PSUBB,
and the register /7 form of PSLLDQ with an immediate byte. Each half load
reads exactly eight bytes through the established transactional RAM path,
updates the selected XMM half and preserves the other half. Unaligned and
cross-page sources are supported; a failed second-page check leaves XMM
and operand A/D state unchanged, and MMIO is not invoked.

PSUBB subtracts each byte modulo 256, including aliases. PSLLDQ shifts
bytes toward the high end, inserts low zero bytes and clears the whole
register for counts of sixteen or more. Its ModR/M opcode-extension bits
are checked separately from the destination. All forms preserve flags and
other floating-point metadata, retain the diagnostic/control gates and
refuse unsupported prefixes. Memory comparison, POR, PSRLDQ, register
MOVDQA and other long-loop forms remain outside this patch.

## Focused validation

The test embeds three byte-exact selected fragments and the actual signed
table entry. It checks the first MOVLPD at the observed RIP before running
the remaining selected path. Twenty-two additional cases introduce a
first-block/tail mismatch or an earlier terminator; the expected return
value, retirement count, complete source image and untouched state are
checked in all 23 cases. These variants are synthetic test inputs.

Further tests cover all sixteen half-load destinations, unaligned loads,
an eight-byte source ending exactly at an unmapped page boundary,
cross-page rollback, read-only/user/MMIO/backing boundaries, all 16x16
PSUBB register pairs, every PSLLDQ byte count for all sixteen destinations,
control faults, prefixes, truncated fetches and default/systemless gates.
All prior S15-S22 regressions remain enabled.

Both strict candidate binaries pass. The identical final test compiled
against all unchanged source/header files from baseline `1cebe840` fails
with unsupported guest instruction (5), zero retirement, at exact RIP
0x4b9fe6. Positive and negative receipts include commands, test/binary hashes
and captured output. Their shared test SHA256 is
`ffda1569ea11eca49be26ca04114a589d43a40b3bdceffa52672ef36c68c68ac`.

The independent reviewer re-ran both positive binaries, verified all 81
materialized baseline files, the three code fragments, all sixteen GPRs,
the static/vDSO windows and signed table slot, and approved the production
semantics and focused tests with no remaining blocking findings.

These are host USIR results. Native AArch64 execution and the subsequent
physical S24 run remain for the parent hardware workflow. The parent also
prepared separate, independently reviewed post-stop operand telemetry to
reduce input ambiguity on later stops. No successful init-script body,
shell or uname is claimed by this patch.
