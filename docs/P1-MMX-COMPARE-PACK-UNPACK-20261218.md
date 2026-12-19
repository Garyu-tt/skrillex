# Diagnostic MMX comparison, packing and unpacking

## Qualified result

This change adds the fifteen original MMX compare, pack and unpack operations
to the existing diagnostic MMX execution route. Source commit
`8d3b2d7af2cbe5f7c614a98c42d7eda7c1c9a9e6` is based on integrated commit
`fef2a1c868778eee21c735a48b9e924782edfc3d`. It changes the integer helper and
decoder, adds a native/guest regression and keeps the combined SSE witnesses
and CPU CI gate consistent with the new instruction admissions. It introduces
no new opcode-enum values or executor control path.

The host and WSL native AMD64 oracles agree on 450,816 packed result cases.
Reference and native AArch64 modes agree on the same corpus digest and each
pass 16,890 guest controls. The previous MMX ALU and complete related SSE
regressions also pass. All code remains behind `SKR_DIAGNOSTIC_TRACK_OS_XMM`.
CPUID.MMX, FXSR, SSE and SSE2 are unchanged. This family does not complete the
MMX ISA, its prefix/exception contract, guest SMP or physical Switch acceptance.

## Instruction contract

The forms use `0F opcode /r` without a mandatory 66/F2/F3 prefix. The
destination is always a physical MMX register and is always 64 bits wide.

| Instructions | Opcodes | RAM source bytes | Result |
| --- | --- | --- | --- |
| PUNPCKLBW, PUNPCKLWD, PUNPCKLDQ | 60, 61, 62 | **4** | Interleave low halves, destination element first |
| PACKSSWB | 63 | 8 | Signed words to saturated signed bytes |
| PCMPGTB, PCMPGTW, PCMPGTD | 64, 65, 66 | 8 | Signed greater-than, all-one or all-zero result per lane |
| PACKUSWB | 67 | 8 | Signed words to saturated unsigned bytes |
| PUNPCKHBW, PUNPCKHWD, PUNPCKHDQ | 68, 69, 6A | 8 | Interleave high halves, destination element first |
| PACKSSDW | 6B | 8 | Signed doublewords to saturated signed words |
| PCMPEQB, PCMPEQW, PCMPEQD | 74, 75, 76 | 8 | Equal comparison, all-one or all-zero result per lane |

PACKUSWB interprets its input words as signed, so negative inputs become zero.
Packing places the converted old destination in the low half and the converted
source in the high half. The helper uses explicit bounded `int64_t`
conversions and unsigned masks; it does not depend on signed overflow or
out-of-range signed narrowing. Greater-than comparisons flip the lane sign bit
and compare the resulting unsigned values. Equal-register cases capture both
original operands before producing the result.

The distinction between the m32 low-unpack and m64 high-unpack operands is
architectural. Intel describes the MMX low forms as m32 and explicitly states
that the high forms access the full m64 even though only the upper half feeds
the result. See the [Intel SDM low-unpack section](https://cdrdv2-public.intel.com/874240/325462-090-sdm-vol-1-2abcd-3abcd-4.pdf#page=1799)
and [high-unpack instruction entry](https://intel.github.io/SDM/instruction/PUNPCKHBW-PUNPCKHWD-PUNPCKHDQ-PUNPCKHQDQ.html).
[PACKUSWB](https://intel.github.io/SDM/instruction/PACKUSWB.html) specifies the
signed-to-unsigned saturation behavior.

## State and fault behavior

These operations reuse the already qualified MMX/x87 physical bank. Successful
retirement writes the destination's 64 data bits, sets its exponent bits to
FFFF, marks every x87 tag occupied and sets TOP to zero. GPRs, RFLAGS, unrelated
physical x87 payloads, XMM registers and MXCSR are preserved.

The existing MMX control gate remains unchanged: EM, TS and pending unmasked
x87 exceptions are checked before any operand access, with #UD, #NM and #MF
priority. OSFXSR is not required for MMX. Reads stage their full four- or
eight-byte span before the register/tag/TOP changes. A page-table alias sees
the staged accessed-bit overlay. Faults, MMIO and missing physical RAM retain
the existing no-partial-commit behavior.

The regression covers all eight destinations, all eight register sources and
no REX plus every REX byte from 40 through 4F. REX.R and register-form REX.B do
not create additional MMX registers; W is ignored. B/X still extend memory
addressing. Memory cases include SIB, RIP-relative, FS/GS, unaligned reads,
cross-page reads and a page-table alias. The 270 guest span controls place
between zero and eight accessible bytes before either a missing page or MMIO.
Low-unpack succeeds with four accessible bytes and does not read the unused
next page; the other forms require eight.

Address-size override, LOCK, F2/F3 and other unqualified prefix combinations
continue to be refused. FS/GS register forms are outside this subset. The
profile does not claim general architectural #UD delivery for invalid prefix
forms, #AC, debug exceptions or complete segment handling. Noncanonical
addresses keep the existing diagnostic failure behavior. The 66 forms retain
their existing XMM meanings or refusal and cannot enter this MMX helper.

## Native corpus and guest controls

The ordered result corpus is sealed by this SHA-256:

```text
be25426e712b62b3be177d37236d9007d065ddd37670be85d8a4373c363b9604
```

| Corpus component | Packed cases | Coverage |
| --- | ---: | --- |
| Byte equality and signed greater-than | 16,384 | Every byte operand pair, eight pairs per vector |
| Word equality and signed greater-than | 393,216 | Every word value against twelve endpoints/patterns, four lanes per vector |
| Signed/unsigned word-to-byte packing | 32,768 | Every word value in both input halves for both pack operations |
| Low/high unpack basis | 768 | Every individual input bit in both operands for all six unpacks |
| All fifteen operations | 7,680 | Sixteen-by-sixteen endpoint combinations and 256 deterministic random vectors each |
| **Total** | **450,816** | Scalar model, production helper and actual AMD64 instructions agree |

The native arithmetic harness also checks unchanged host flags and MMX
tag/TOP/destination-exponent observations before restoring the saved FX image.
A separate protected-tail-page oracle performs 135 memory-boundary probes
(fifteen instructions with zero through eight accessible bytes). It confirms
the four-/eight-byte distinction on both qualified AMD64 hosts, independent of
the guest paging implementation.

The 16,890 controls per guest mode comprise 16,320 register encodings, 90
memory/alias cases, 120 operand/control-fault cases, 90 prefix/fetch boundaries
and 270 operand-span cases. The default-disabled target checks all thirty
register/memory forms and the unchanged CPUID bit.

The original SSE refusal table contained five newly supported MMX witnesses:
`0f60c0`, `0f61c0`, `0f74c0`, `0f7400` and `0f76c0`. They are preserved as
positive unpack/equality controls with known results, OSFXSR disabled and XMM
preservation checks. The memory equality witness uses mixed equal/different
bytes, so it cannot pass by producing a constant all-zero or all-one mask.

## Qualification evidence

The evidence lives in `docs/evidence/p1-mmx-compare-pack-unpack-20261218/`.
It retains the final host build and execution, ASan/UBSan, the initial native
corpus-recording run, the exploratory footprint source/output, WSL driver
receipts, exact commands and streams, source hashes and independent review.
Leak detection is disabled for the sanitizer run; address/undefined-behavior
checks remain active and fail on an error.

The ARM driver completed **18 commands in 78.12 seconds**, exit zero. It ran
the WSL native AMD64 oracle, cross-built and ran the new enabled/default tests,
the previous MMX ALU and the related SSE enabled/default tests. Both guest
execution modes pass on AArch64. Without the diagnostic macro, base/candidate
`x64_run.c` and `x64_lift.c` objects are byte-identical. The driver records the
host CPU and compiler/QEMU versions; this is user-space AArch64 emulation in
WSL, not physical hardware acceptance.

Build inputs were copied from the preceding immutable MMX qualification into
separate base/candidate directories. A sealed base patch reconstructs the
selected inputs from integrated base `fef2a1c`; a second sealed patch applies
this family. The unused SoftFloat vendor library is not linked into these
targets. The manifest states that this is a reconstruction of selected build
inputs, not a complete checkout of every file in the logical base tree.
Every selected base/candidate hash is checked before compilation, and the
original donor hashes are checked again afterward.

Independent review **passed without blocking findings**. In addition to fresh
owner-target builds, the reviewer ran a separate MM6/MM7 native oracle at
`-O3` with UBSan: 3,145,728 doubleword compare/packing cases passed. Independent
guest probes passed all 105 combined EM/TS/pending-x87 priority cases and 120
physical-RAM region-size cases, separating physical backing boundaries from
page permissions. Three native high-unpack head-guard probes also faulted when
the low 32 bits were unreadable but the high 32 bits were valid. Together with
the tail probes, these establish both sides of the high-unpack memory span on
the tested host.

The review, its three independent source programs and command streams are
retained under `independent/`. The evidence verifier requires its passing
verdict, unchanged input hashes and successful targeted commands. The final
source hash set is separate from historical input metadata so later integrated
source changes cannot silently be called this exact freeze.

```sh
make -j2 build/x64-mmx-compare-pack build/x64-mmx-compare-pack-default \
  build/x64-mmx-alu build/x64-system-sse-move
./build/x64-mmx-compare-pack
./build/x64-mmx-compare-pack-default
./build/x64-mmx-alu
./build/x64-system-sse-move
python3 docs/evidence/p1-mmx-compare-pack-unpack-20261218/verify.py --strict-source
```

Without `--strict-source`, the verifier checks the sealed historical
qualification and does not assert equality with a later integrated HEAD.
It also passes with Python optimization enabled. `test_verifier.py` checks
temporary copies: an unsealed stream change is rejected by its artifact hash,
and a resealed wrong corpus is rejected by the independently pinned digest.
The recorded controls are in `verifier-controls.json`; the source tree is not
modified by those rejection tests.
Combined CPU CI builds current source and requires the new guest native result
on its ARM64 runner. Multiply, shifts and remaining MMX completeness work are
separate families; CPUID promotion still requires their own audit and the
remaining architecture/exception obligations.
