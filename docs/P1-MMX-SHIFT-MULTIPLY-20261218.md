# P1 original MMX shifts and word multiplication

## Qualified source and scope

The diagnostic MMX execution path now implements the remaining original packed shifts and word multiplication group. The source freeze is `9a09d1d8d16ff7a30b3bb8964fd94b97899795e4`, tree `6d539c7d277bd08b5bfc92aa49cf863be9d7441e`, based on `d23e3cb74a629ce729bf29cd77a2f1601e5f2e44`. The production changes are confined to the existing integer helper, decoder and execution path. `SKR_DIAGNOSTIC_TRACK_OS_XMM` remains the admission gate. CPUID.MMX, FXSR and SSE advertisement are unchanged.

The recorded source freeze is historical. Subsequent integration must preserve the already integrated enum values, retain existing Makefile targets, and rebuild the affected tests. The evidence verifier's `--strict-source` option binds the current checkout to the qualified input hashes; its default mode checks the recorded historical qualification.

| Mnemonic | Variable form | Immediate form | Result and count semantics |
| --- | --- | --- | --- |
| PSRLW | `0F D1 /r` | `0F 71 /2 ib` | Logical right shift of four 16-bit lanes |
| PSRLD | `0F D2 /r` | `0F 72 /2 ib` | Logical right shift of two 32-bit lanes |
| PSRLQ | `0F D3 /r` | `0F 73 /2 ib` | Logical right shift of one 64-bit lane |
| PSRAW | `0F E1 /r` | `0F 71 /4 ib` | Arithmetic right shift of four 16-bit lanes |
| PSRAD | `0F E2 /r` | `0F 72 /4 ib` | Arithmetic right shift of two 32-bit lanes |
| PSLLW | `0F F1 /r` | `0F 71 /6 ib` | Logical left shift of four 16-bit lanes |
| PSLLD | `0F F2 /r` | `0F 72 /6 ib` | Logical left shift of two 32-bit lanes |
| PSLLQ | `0F F3 /r` | `0F 73 /6 ib` | Logical left shift of one 64-bit lane |
| PMULLW | `0F D5 /r` | — | Low 16 bits of each signed 16×16 product |
| PMULHW | `0F E5 /r` | — | High 16 bits of each signed 16×16 product |
| PMADDWD | `0F F5 /r` | — | Adjacent signed 16×16 products summed into two 32-bit lanes |

The variable shift count is the entire unsigned 64-bit source operand. It is not masked to five or six bits. Counts at or above the lane width yield zero for logical shifts and sign fill for arithmetic right shifts. Immediate counts use the entire unsigned byte. Variable memory forms read all eight bytes, including when the count is zero. Immediate forms require a register ModRM; original MMX has no `0F 73 /4` arithmetic qword shift. These rules follow the Intel instruction descriptions for [PSLLW/PSLLD/PSLLQ](https://intel.github.io/SDM/instruction/PSLLW-PSLLD-PSLLQ.html), [PSRLW/PSRLD/PSRLQ](https://intel.github.io/SDM/instruction/PSRLW-PSRLD-PSRLQ.html) and [PSRAW/PSRAD](https://intel.github.io/SDM/instruction/PSRAW-PSRAD-PSRAQ.html).

The helper uses unsigned shifts and explicit sign extension, avoiding signed-shift and overflow assumptions in C. Multiplication and pair sums use signed 64-bit intermediates, followed by explicit lane truncation. In particular, PMADDWD's two `-32768 × -32768` products sum to `0x80000000` after 32-bit truncation, as specified by [Intel's PMADDWD description](https://intel.github.io/SDM/instruction/PMADDWD.html).

## Shared state and exception boundaries

The new forms reuse the shared x87/MMX physical register bank. Successful execution marks the bank occupied, sets TOP to zero, writes the destination exponent to `FFFF`, and preserves unrelated XMM data and integer flags. A zero shift count still performs the instruction's MMX state transition. CR4.OSFXSR is not required for these MMX forms.

Existing execution gates remain ordered as CR0.EM → #UD, CR0.TS → #NM, then pending x87 ES → #MF. Complete instruction fetch and decode precede those execution checks. Operand translation and backing validation are staged before the register-bank commit; an operand fault does not partially alter MMX/x87 state. The new immediate instruction enum is appended after the existing conditional SSE entries. The freeze preserves all 60 default-profile, 141 diagnostic-profile and 144 combined-profile pre-existing enum values.

All 16 ordinary REX byte values were checked for the new forms. Immediate MMX register selection uses the physical eight-register bank: REX.R and REX.B do not extend the opcode extension or MMX register number, and REX.W does not change the lane width. Address registers in variable memory forms retain their normal B/X extension semantics.

The old related-SSE refusal fixture for `0F 72 F2 18` is now a positive PSLLD `mm2,24` control. It checks the result, MMX tag/exponent transition and XMM preservation with OSFXSR disabled. The distinct `0F 73 FA 04` form remains unsupported; it is not an original MMX instruction.

## Measured qualification

The reproducible arithmetic corpus digest is:

```text
e87570f9a20413dc83383692d58e9d04bcef1dc9f3ec8e71be2a1b49f6d60b11
```

| Check | Measured scope |
| --- | --- |
| Native AMD64 arithmetic | 1,912,320 result cases, including 557,056 immediate executions |
| Immediate coverage | All 256 counts, all basis bits and selected edge patterns for all eight forms |
| Variable count coverage | Width boundaries, counts 0–255, and each of the 64 count bits; high count bits are significant |
| Word exhaustiveness | All 65,536 word values packed across lanes for selected shift counts and multiplication partners |
| Native memory footprints | 308 probes: 297 tail spans and 11 head guards; full m64, including zero count |
| Native immediate REX | 128 probes: all eight forms × all 16 REX bytes |
| Guest controls | 49,042 checks per execution mode and diagnostic macro profile |
| Sanitizers | AddressSanitizer and UndefinedBehaviorSanitizer, recovery disabled |
| Independent review | Fresh GCC 14.2 `-O3 -fstrict-aliasing` builds of all three targets, plus 2,187 native assembly paths audited |

The numerical model routes bits independently of the production helper. Native assembly executes the encoded instructions and records flags and FXSAVE state. The independent reviewer checked that saved host state, measured state, operands and outputs occupy distinct stack ranges in all 2,048 immediate, 11 variable and 128 REX paths. Its 20 source hashes match the frozen source exactly.

Guest cases cover register aliases, all eight MMX registers, REX selection, SIB/RIP/FS/GS memory, unaligned and cross-page accesses, staged page A-bit aliases, missing backing and MMIO refusal, and complete-instruction fetch/NX boundaries. Immediate controls include every opcode/ModRM combination, the absent final immediate byte, exact instruction end, and all seven nonzero EM/TS/ES combinations. Related SSE, masked SoftFloat SSE, prior MMX ALU and compare/pack/unpack suites are retained because the change shares their decoder/runtime and updates one formerly negative fixture.

ARM qualification uses an isolated WSL directory and QEMU AArch64 with `-cpu cortex-a57`. The cross-compiled executable exercises both the interpreter/reference and generated native AArch64 guest paths. This is not a physical Switch result. The driver reconstructs all 122 baseline and 124 candidate compile/header/vendor inputs in its own clones and checks their hashes; unrelated files in those clones are not claimed to match the logical Git base tree. It checks the original donor's commit, tree and clean status before and after the job. Default-profile `x64_run.c` and `x64_lift.c` object bytes are compared across baseline and candidate.

The recorded job completed successfully in 143.84 seconds, with all 19 commands returning zero. The Intel host reproduced the full native arithmetic and footprint corpus. Both diagnostic macro configurations passed 49,042 reference and 49,042 generated native AArch64 guest checks each. Related full SSE, masked SoftFloat SSE, MMX ALU and compare/pack/unpack tests passed on the same reconstructed source. Both default object pairs were byte-identical; the donor remained clean at commit `f393c2468a791dbaf3c8d740eebcc2539623e246`, tree `a3a37993b2203f63f440b75341591e6fed73adf5` before and after execution.

See the sealed [evidence packet](evidence/p1-mmx-shift-multiply-20261218/README.md) for command records, raw streams, source identities, launch receipt, final ARM outcome and independent review. The early unused-static-helper compile failure is retained as a development failure before the final source freeze; the subsequent strict builds pass.

## Remaining original-MMX contract audit

With this group, the diagnostic decoder contains the conventional original-MMX opcode inventory: 44 binary ALU rows, eight immediate-shift rows, four MOVD/MOVQ transfer directions and EMMS. Those 57 encoding rows represent 47 mnemonics. This opcode inventory does not establish architectural state, prefix and fault closure, so CPUID.MMX remains clear.

| Area | Qualified or recorded behavior at this freeze | Remaining work before a broader baseline claim |
| --- | --- | --- |
| Defined memory address-size override | 67 MMX memory forms are refused by the existing scanner gate | Long-mode 32-bit effective-address wrap/zero extension, segment-base addition and associated faults |
| Defined memory segment overrides | Existing FS/GS memory forms are covered; general CS/DS/ES/SS forms are not admitted | Explicit memory-form admission and default/override segment tests |
| Noncanonical spans | Fail closed at the prepared memory-fault boundary | Architectural #GP/#SS selection with error code zero, segment defaults and canonical-end crossing |
| Alignment checking | RFLAGS.AC is excluded by the current global prepared profile | Architectural #AC is unimplemented and unqualified |
| Illegal LOCK | Unsupported-guest refusal in this historical source | Architectural #UD and priority controls; a separate root-owned lane addresses this without changing this freeze |
| Instruction length and scanner grammar | Existing admitted forms and final-byte/NX controls are covered | Broader defined prefix grammar and length/fetch-priority closure as admission expands |
| Reserved register-only prefixes | Register-only address/segment and F2/F3 forms are refused | No mandatory MMX guarantee is inferred from reserved or unpredictable encodings |

Intel SDM Volume 1 §9.6.9 Table 9-3 distinguishes defined memory address/segment prefixes from reserved register-only address/segment prefixes and reserved F2/F3 forms; LOCK explicitly requires #UD. The [primary manual](https://cdrdv2-public.intel.com/874240/325462-090-sdm-vol-1-2abcd-3abcd-4.pdf#page=251) is the basis for this distinction. Observed hardware tolerance of reserved register-only prefixes is not promoted into a mandatory CPUID requirement. Repeated or reordered REX bytes also remain recorded scanner refusals without asserting that every such sequence is architecturally valid.

The independent [contract audit](evidence/p1-mmx-shift-multiply-20261218/contract-audit/AUDIT.md) preserves the base-source review and this primary-source correction. The shifts/multiply source does not modify the common prefix parser or CPUID policy.

## Reproduction

```sh
make -j2 BUILD_DIR=build-mmx-shift build-mmx-shift/x64-mmx-shift-multiply build-mmx-shift/x64-mmx-shift-multiply-default build-mmx-shift/x64-mmx-shift-multiply-sse
./build-mmx-shift/x64-mmx-shift-multiply
./build-mmx-shift/x64-mmx-shift-multiply-default
./build-mmx-shift/x64-mmx-shift-multiply-sse
python3 docs/evidence/p1-mmx-shift-multiply-20261218/verify.py --strict-source
python3 -O docs/evidence/p1-mmx-shift-multiply-20261218/verify.py --strict-source
```

The historical raw scripts and command arguments specify the ARM reconstruction, compiler flags, corpus digest and Cortex-A57 emulator profile. Reuse those inputs in a new owned directory for a fresh run; the retained launch directory is an immutable result record.
