# Independent x87 memory value review

PASS for the declared diagnostic memory-transfer subset. No blocking production defect found.

Reviewed production commit `6192e8fd6d7e305c80f20a9126fc21ef1c490e97` and the test-only lifetime fix `bddad8ca0e481800bd3350ce57fbaa162e0aeb13`. The final thirteen source hashes were checked before and after the independent commands. No implementation source was edited by the reviewer.

## Source and architectural audit

The binary32/binary64 expansion uses integer fields. Normal values and infinities preserve sign and precision; subnormal normalization gives the correct extended exponent and raises DE. NaN payload/sign survive expansion, with SNaNs quieted only in the candidate payload and IE reported to the caller. An unmasked invalid operation suppresses the push, so the quieted candidate does not escape. The ten-byte path is an opaque transfer and does not invent numerical conversion for unsupported encodings.

The executor checks pending #MF before operand translation and retains the existing CR0.EM/TS #NM gate. The MMU profile requires CR0.NE, so this does not introduce an IRQ13 alternative. Complete operand staging precedes stack/value exceptions. A full destination stack overrides input SNaN/denormal classification, sets IE/SF and C1, and follows the invalid mask for the push. Unmasked denormal loads still push the exact value and leave a deferred exception. The next waiting instruction takes #MF.

FSTP m80 validates the full write operand before changing floating-point state. An unmasked empty stack updates exception metadata without a memory write or pop. A masked empty stack writes the canonical indefinite encoding and pops. Nonempty ten-byte payloads copy raw, including unsupported encodings. The old restricted FST/FSTP m32/m64 paths are preserved rather than being presented as newly complete.

The staged read observes pending accessed bits through an operand/page-table alias. Stores use the shared staged writer and invalidate translated blocks, including the tested code alias. Source review confirms failure paths do not call MMIO or partly publish the operand transaction. Native user-space probes establish value/stack and exception priority; they do not directly measure host page-table A/D bits. Those are guest transaction assertions and implementation review.

Default segments distinguish RSP/RBP from R12/R13. FS/GS bases are added before canonicality checks. New #SS/#GP delivery uses a zero error code and a fault frame at the original RIP. The native fault oracle independently confirms #MF ahead of bad addresses and RSP/RBP #SS versus R12/R13 #GP. Instruction-fetch faults, operand protection failures and x87 state preservation are exercised separately.

## Independent execution

GCC 14.2.0 compiled all three targets with `-O3 -g -fstrict-aliasing`, retaining Werror and assertions. Final results:

- 8,960 native-compared guest value cases; corpus `ba72b97764968f6663214140ef0328241e9bca256c73fc8d3f80c62dc1785d56`.
- 1,049 guest transaction/control cases, including 56 further native value comparisons in the addressing cases.
- Default-disabled forms and absent CPUID.FPU.
- 164 real AMD64 #PF/#MF/#SS/#GP probes, including every operand split and write-protected spans.
- Host reported AuthenticAMD signature `00a10f11`; the raw feature metadata is preserved.

The main oracle's four instruction paths were inspected in the final optimized disassembly. All use distinct live stack ranges:

| Object | Observed location | Size |
| --- | --- | --- |
| Operand memory | RSP + 00 | 10 bytes |
| FNSTENV result | RSP + 10 | 28 bytes |
| Saved host FXSAVE image | RSP + 30 | 512 bytes |
| Requested FXSAVE image | RSP + 230 | 512 bytes |
| Result FXSAVE image | RSP + 430 | 512 bytes |

The hardware result is saved before FNSTENV masks exceptions; the host image is restored at the end of each assembly block. No requested/saved/result overlap was observed. The fault oracle uses an alternate signal stack so its mandatory noncanonical RSP probe can recover through siglongjmp.

## Resolved finding

The first strict O3 build failed `-Werror=clobbered` because `noncanonical`'s expected-vector argument crossed sigsetjmp/siglongjmp. The owner changed that argument to volatile in the test-only follow-up. The final build passed with no warning suppression. The original failure and final successful commands are retained.

## Limits

This review does not certify complete x87 arithmetic, general rounded m32/m64 stores, #AC, guest SMP, CPUID promotion or physical Switch acceptance. FIP/FDP/FOP/selectors retain the declared Intel-style guest metadata model; the native oracle deliberately does not assert universal equality for those fields across AMD/Intel optimization policies. Undefined condition-code fields are excluded from the native comparison. Future integration must preserve the separate MMX/SSE classification and rerun combined tests on the integrated source.
