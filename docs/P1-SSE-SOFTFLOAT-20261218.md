# Masked SSE/SSE2 guest arithmetic, 2026-12-18

This change connects the previously qualified integer SoftFloat library to real
legacy x86-64 instruction decoding and execution. It adds ADD, SUB, MUL, DIV and
SQRT in all four PS/PD/SS/SD forms, for register and RAM operands. It is a partial,
default-disabled diagnostic capability. CPUID remains unchanged: this change
does not advertise complete SSE or SSE2.

## Enabling the qualified subset

`SKR_DIAGNOSTIC_SSE_SOFTFLOAT` requires `SKR_DIAGNOSTIC_TRACK_OS_XMM`.
The explicit `ld16-reference-softfloat` and
`aarch64/ld16-fixed-replay-softfloat` runtime targets link the existing C-ABI
SoftFloat archive with the C linker. Existing default and diagnostic targets do
not gain this option or a new library dependency. The ordinary and previous
diagnostic decoder/executor objects remain byte-identical to their pre-change
objects in the recorded AMD64 and AArch64 comparisons.

```sh
make -j2 check-x64-sse-softfloat
make -j2 check-x64-sse-softfloat-aarch64
make -j2 build/ld16-reference-softfloat
make -j2 build/aarch64/ld16-fixed-replay-softfloat
```

The host check uses actual AMD64 instructions when compiled for AMD64. The
AArch64 check uses the native-qualified corpus digest and exercises reference
and native execution modes under QEMU. The GitHub workflow also schedules the
check on native `ubuntu-24.04-arm` hardware. Arithmetic itself remains the integer
SoftFloat implementation in either execution mode; this is not a native vector
translation or acceleration claim.

## Instruction and state contract

| Legacy mandatory prefix | Form | Arithmetic lanes | Memory read | Destination rule |
| --- | --- | --- | --- | --- |
| None | PS | Four binary32 lanes | 16 bytes, aligned | Replace all 128 bits |
| `66` | PD | Two binary64 lanes | 16 bytes, aligned | Replace all 128 bits |
| `F3` | SS | One binary32 lane | Exactly 4 bytes | Preserve bits 127:32 |
| `F2` | SD | One binary64 lane | Exactly 8 bytes | Preserve bits 127:64 |

The five opcode bytes are `58` (ADD), `5C` (SUB), `59` (MUL), `5E` (DIV), and
`51` (SQRT), following `0F`. Binary operations use the old destination as the
left input. SQRT uses the source input. Register aliases, XMM8–XMM15, REX.R/B,
memory REX.X, SIB, RIP-relative addressing, address-size truncation, FS/GS base
addition and ignored REX.W are included in the qualification. The last effective
REX wins; a subsequent legacy prefix cancels an earlier REX. Repeating one
mandatory-prefix kind is accepted. Conflicting `66/F2/F3`, VEX, EVEX and
instructions exceeding 15 bytes remain refused.

All six MXCSR exception masks must be set. The implementation uses each
instruction's current rounding mode, DAZ and FTZ, retains incoming sticky flags,
and ORs the flags from every arithmetic lane into MXCSR. Any unmasked exception
or reserved MXCSR bit causes `UNSUPPORTED_GUEST` before operand access, A/D
changes or destination modification. This includes an unmasked instruction whose
particular inputs would not raise an exception.

The architectural commit occurs after the complete RAM operand and all lanes
have succeeded. A page-table alias observes its pending accessed bit without
publishing that bit early. Scalar operations retain the destination's upper
bytes. Other XMM registers, x87 state and general registers remain unchanged.
Successful retirement advances RIP once and preserves flags.

Complete LOCK forms deliver #UD before checking TS or reading memory. CR0.EM or
missing CR4.OSFXSR produces #UD, ahead of CR0.TS producing #NM. These gates precede
operand translation. For qualified canonical packed operands, 16-byte
misalignment produces #GP before a possible page fault. Scalar reads can cross a
page boundary and read only their four or eight bytes. Failed operands cannot
partly write a destination or set their staged data A/D bits. MMIO is refused
without calling a device hook.

## Evidence and independent review

The production freeze is `3a78c2c15b782279a36cfb535aaaecc6af69dddb`. Test-only
follow-up `1de175cc1b78287f854e2f3017a6607983290463` makes the test generator's
byte bound explicit for GCC's strict `-O3` build. It changes no production file,
random-number sequence or expected arithmetic result.

The native-qualified 20,480-case corpus digest is:

```text
7f2c6d44b4a39dfc422668fd6d3a5034223ffd7cce45df6cc8c84fb220b2230e
```

Each enabled execution mode runs 32,513 guest controls. The hashed matrix covers
all 20 instruction forms, 16 combinations of rounding/DAZ/FTZ, incoming sticky
flags, edge values and deterministic random data. Additional controls cover
every destination/source register pair, both values of REX.W, addressing forms,
upper-lane preservation, instruction-fetch truncations, page-table aliases,
exact operand spans, exception priority and every reserved MXCSR bit. An
LDMXCSR–ADDSS–STMXCSR stream checks that accumulated flags survive retirement.

The real AMD64 oracle separately checks 20 packed-misalignment/scalar-page fault
cases and 20 reads ending exactly at an inaccessible page. Its normal register
and memory arithmetic paths compare the complete XMM payload and MXCSR against
guest execution. AMD64 assembly is never used as an arithmetic fallback on
AArch64: the AArch64 result is checked against the frozen digest.

Independent review rebuilt the final source with GCC 14.2.0,
`-O3 -g -fstrict-aliasing`, Werror and assertions. All three profiles passed.
The reviewer audited all 40 generated oracle paths and confirmed separate saved,
requested and result MXCSR slots and a separate 16-byte result slot. Both the
first warning and its successful correction remain in the evidence. The owner
also qualified the final harness under UBSan and ran the existing full SSE suite
with the new option enabled.

| Qualification | Recorded result |
| --- | --- |
| Host AMD64, final harness, UBSan | 32,513 controls; native boundary checks; both disabled profiles PASS |
| Independent AMD64, GCC 14.2.0, strict O3 | Same corpus and controls; 40 oracle assembly paths audited |
| Laptop Intel Core i5-11300H, native x86-64 | Same hardware oracle corpus and boundary checks PASS |
| GCC 15.2.0 AArch64 / QEMU, Cortex-A57 flags | Reference and native modes each pass 32,513 controls and the same corpus |
| Existing SSE suite with new option | Host reference plus ARM reference/native PASS |
| Default and previous diagnostic objects | Four identical baseline/candidate pairs on each architecture |
| Runtime builds | Host reference and static ARM fixed-cache targets link successfully |

The complete records live in
[`evidence/p1-sse-softfloat-20261218`](evidence/p1-sse-softfloat-20261218).
They retain source hashes, command arguments, raw outputs, native corpus, object
comparisons, runtime build results, ARM source-transfer receipts, independent
review and unsuccessful development attempts. The original host object
comparison selected moving `HEAD`; it is explicitly superseded by the comparison
against pinned pre-change commit `7d9a40acf1982c1d6649082636af077f31c84d47`.

`tools/verify_sse_softfloat_evidence.py` checks the complete sealed artifact
inventory and recorded result relationships. `--strict-source` also requires the
current checkout to match every qualified source hash; this is used before
publication. The default check verifies historical evidence without implying
that later edits to shared decoder files were covered by this older freeze.
CI separately recompiles and executes the current source.

## Remaining boundaries

This is not a full SSE/SSE2 or AMD64 architectural contract. Unmasked #XM, #AC
alignment checking, conversions, comparisons, MIN/MAX, reciprocal or reciprocal
square-root approximation, VEX/EVEX and guest SMP are outside this change.
Noncanonical addresses retain the existing runtime's fail-closed memory-fault
behavior; this change does not claim complete #GP/#SS address exception
classification. MXCSR refusal precedes operand faults by the explicit diagnostic
contract.

No stock-glibc ISA gate is bypassed, no CPUID feature is added, and no physical
Switch, serial, USB or network action forms part of this qualification. Runtime
link checks do not claim a stock kernel boot, `/init` progress, KDE, guest
graphics or accelerated presentation.

The recorded runtime build inherits the base revision's
`LD16_DIAGNOSTIC_FLAGS`, including its pre-existing historical partial-x87
advertisement override. This change does not add that override. The separate
honest-CPU-profile change removes it from ordinary runtime recipes. Combining
that policy with this family should retain its actual guest CPUID check;
the new runtime targets refer to the shared flags and do not hard-code an
advertisement. The arithmetic regression itself never enables the historical
override. The unchanged SSE/SSE2 CPUID boundary is not a claim that the older
base runtime profile already cleared every other partial feature.

Architecture references are the
[Intel SDM](https://cdrdv2-public.intel.com/825743/325462-sdm-vol-1-2abcd-3abcd-4.pdf),
its [ADDSS entry](https://intel.github.io/SDM/instruction/ADDSS.html) for the legacy
scalar destination rule, and its
[ADDPS entry](https://intel.github.io/SDM/instruction/ADDPS.html) for the packed
operation. The [SoftFloat foundation record](P1-SOFTFLOAT-FOUNDATION-20261218.md)
contains the Bochs pin, byte-preserved vendor provenance, license closure and
207,360-case numerical qualification.
