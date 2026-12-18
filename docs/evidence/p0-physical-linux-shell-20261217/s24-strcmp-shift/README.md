# S24 observed strcmp register-copy and byte-shift path

Source `abc756f2642b9b17833f42e026b79b2e00593091` passed the preceding
strcmp boundary. The auxiliary reference run then stopped at RIP
`0x4ba8f4`, beginning `66 0f 6f e2 66 0f 73 db 07 66 0f 73 fa 09`:
register MOVDQA, PSRLDQ by seven and the already implemented PSLLDQ by nine.
Physical S24 confirmed the same stop, counters, all sixteen GPRs and both
64-byte operand windows. It retired 121,404,351 instructions in 29,288
calls, with 13,450,835 native syncs, raw status 3, and host uptime 13908.39
to 14073.80 seconds (165.41 s). The preserved physical `sample-24.tgz`
archive has SHA256
`5c479f35c0737ab9dbe3033024e6ce395faded1ec7ae66b64f6769d56fb8b747`.
The init-script body and interactive shell were not observed in S24.

## Captured input and exact continuation

The new post-stop telemetry directly captured RSI=`0x5be960` and
RDI=`0x7f2cb8e88330`, each with 64 readable RAM bytes. `captured-inputs.json`
preserves those windows, all stop/GPR fields, source hashes and a mechanical
comparison showing that the reference and physical fields are identical.
The pinned BusyBox is unchanged, SHA256
`7ae95c260622412ceba6eb9f45d68f616cdc091a1d71d6c0a08b5875bb2c31dd`.

XMM state was not directly logged in this run. The test reconstructs the
relevant registers by executing twelve exact, already-supported instructions
immediately preceding the stop. These load xmm3 from RDI, clear xmm0, and
load xmm1/xmm2 from RSI+16/RDI+16. The captured GPR checkpoint must remain
exact after reconstruction. Other initial flags/XMM values, paging and the
return sentinel remain synthetic test state.

| Address | Selected operation |
| --- | --- |
| 0x4ba8f4 | MOVDQA preserves the complete xmm2 block in xmm4 |
| 0x4ba8f8 | PSRLDQ shifts the prior block right by seven bytes |
| 0x4ba8fd | Existing PSLLDQ shifts the next block left by nine bytes |
| 0x4ba902 | POR combines the aligned sixteen-byte string window |
| 0x4ba906 | Existing compare/subtract/mask forms produce mask 0xfdff |
| 0x4ba916 | SUB and JNE select the return path at 0x4bb3c0 |
| 0x4bb3c0 | Pointer adjustment and BSF find the common NUL at index nine |
| 0x4bb3ee | RET returns zero after twenty continuation instructions |

The combined vector is `vdso_time`, NUL, followed by `__vdso`. This branch
is determined from captured memory windows rather than inferred dynamic
operand contents. The saved disassembly and fixture hashes identify the
exact preceding, continuation and return fragments.

## Narrow implementation

Added forms are 66-prefixed register MOVDQA, register POR and register
PSRLDQ with an immediate byte. MOVDQA copies all 128 bits through a temporary
so aliases are defined. POR processes the complete vector and preserves
flags. PSRLDQ shifts bytes toward the low end, inserts high zeros, and
clears the register when the count is sixteen or more. Its /3 encoding
shares the existing explicitly checked immediate-shift decoder with /7
PSLLDQ; other groups, memory operands and unsupported prefixes stay refused.

The existing diagnostic macro and SIMD control-fault checks are retained.
Aligned MOVDQA memory-load behavior is unchanged. Register MOVDQU, memory
POR and unrelated packed shifts are not admitted by this patch.

## Validation and review

The exact witness checks register MOVDQA at the actual RIP, verifies mask
0xfdff before the scalar branch and follows the complete selected path to
its return sentinel. Nineteen tail cases cover the captured input plus
synthetic differing bytes and early NULs, checking return values, retirement
counts and the unchanged complete source image. Both source pages remain
read-only and acquire A without D.

Further tests cover all 16x16 MOVDQA/POR register pairs, self-aliases, high
registers and full-width state preservation. PSRLDQ uses every immediate
count from 0 to 255 for all sixteen destinations, alongside the retained
PSLLDQ matrix. Control faults, mandatory prefixes, group-extension guards,
truncated fetches and default/systemless containment are included. Earlier
S15-S23 witnesses and memory transaction tests remain enabled.

Both strict candidate binaries pass. The identical final test compiled
against all unchanged source/header files from baseline `abc756f` fails
with unsupported guest instruction (5), zero witness retirement, at exact
RIP 0x4ba8f4, after the supported pre-witness reconstruction. Positive and
negative receipts include commands, test/binary hashes and captured output.
Their shared test SHA256 is
`88fdea284646b9cbd5b5ceef01965636d7507e43cd96e8c838f7dc761d9e5d69`.

The independent reviewer re-ran both positive binaries, verified all 81
materialized baseline files, the exact code fragments and physical input
windows, and approved the production semantics and focused tests with no
remaining blocking findings.

These are host USIR results. Native AArch64 execution and the subsequent
physical S25 run remain for the parent hardware workflow. Separate approved
post-stop flags/XMM telemetry will accompany this core to reduce future
register reconstruction. No successful init-script body, shell or uname is
claimed by this patch.
