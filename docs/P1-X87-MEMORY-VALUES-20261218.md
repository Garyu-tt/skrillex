# P1 diagnostic x87 memory values — 2026-12-18

## Result and boundary

This change completes a bounded memory-value family under `SKR_DIAGNOSTIC_TRACK_OS_XMM`: `FLD m32fp`, `FLD m64fp`, `FLD m80fp`, and `FSTP m80fp`. Binary32/binary64 loads now cover every value class, including subnormals and signaling NaNs. The extended-real forms transfer their ten bytes without interpreting, quieting, normalizing or rounding a nonempty payload. Stack overflow/underflow, masks, pending exceptions, address faults and transactional guest memory behavior are included.

Implementation: `6192e8fd6d7e305c80f20a9126fc21ef1c490e97`, based on `0d04fe6fe3e4d69ab48af848053f99de344b12d1`. Test-only GCC14 correction: `bddad8ca0e481800bd3350ce57fbaa162e0aeb13`, it makes an expected exception-vector parameter volatile across `siglongjmp`. Final test-only native-profile follow-up: `03716e7b7da7cd1f09d86ee72dd53b25459febaf`, source tree `7a701d91b96a30741f41e0be73abd98c33fd4482`. Neither follow-up changes production code.

**CPUID.FPU remains clear.** This is a qualified diagnostic family, not a complete x87 implementation or a full CPU-baseline claim. Existing binary32/binary64 stores retain their exact-value-only boundary. Existing register arithmetic, other value families, and unsupported prefixes remain outside this qualification. No physical Switch, serial, USB, guest-SMP or whole-boot execution belongs to this evidence packet.

## Value and stack behavior

The implementation uses only integer operations. Binary32 and binary64 normal values fit exactly in the extended exponent and significand; the load does not use host floating-point arithmetic or depend on the host's rounding environment. Signed zeros and infinities preserve sign. Quiet NaNs preserve sign and payload. The corpus compares results, status, tags and physical register payloads with actual AMD64 instructions.

| Condition | Masked behavior | Unmasked behavior |
| --- | --- | --- |
| Load destination slot is nonempty | Set IE/SF/C1, decrement TOP, push extended indefinite and tag it special | Set IE/SF/C1/ES/B; leave TOP, tags and payloads unchanged |
| Binary32/64 signaling NaN, destination available | Set IE, quiet the payload, push | Set IE/ES/B; suppress the push |
| Binary32/64 subnormal, destination available | Set DE and push the exact normalized value | Set DE/ES/B and still push |
| `FSTP m80fp` source is empty | Set IE/SF, clear C1, store indefinite and pop | Set IE/SF/ES/B, clear C1; no store and no pop |
| Nonempty extended-real transfer | Exact ten-byte transfer; clear C1 | Identical transfer unless a prior unmasked exception is pending |

`FLD m80fp` accepts the raw extended representation, including signaling NaNs, denormals, pseudo-denormals, unnormal values and other unsupported arithmetic encodings. It does not turn an opaque transfer into an arithmetic exception. `FSTP m80fp` similarly preserves every byte from a nonempty source register. Subsequent arithmetic must classify that representation itself.

Extended indefinite is `00 00 00 00 00 00 00 c0 ff ff`. A load stack overflow takes precedence over classification of the fetched source; it does not additionally report an operand DE or signaling-NaN IE. The status oracle masks out C0/C2/C3, whose values are undefined for these operations. The runtime preserves those flags; that preservation is not advertised as a portable architectural result.

## Faults and transactions

Instruction fetch must complete before an execution exception. CR0.EM/TS causes `#NM` before pending `#MF`, and a pending `#MF` is delivered before operand translation or MMIO. The guest checks the complete operand span before a new stack/value exception can mutate x87 state. This is the chosen Skrillex memory-first contract, matching the recorded AMD CPU. The Intel CPU has a different empty-store priority; the measured distinction is preserved below rather than presented as a universal x86 rule.

The executor stages both pages of a split operand. Failed page translation, physical backing, permission or unsupported MMIO checks leave x87/FX state, RAM and staged operand A/D updates unchanged. A successful load reads with its pending A-bit overlay, including a load through its own page-table entry. An unmasked empty-stack store performs no guest RAM or A/D commit. A successful store applies staged writes, then pops and invalidates cached translations. A same-run self-modifying-code test primes an old translation, replaces ten bytes through `FSTP m80fp`, and requires the new instruction bytes on the next visit.

The A/D statements describe and test the emulator's transaction model. The native oracle observes fault delivery and FP/RAM state; it does not measure a physical CPU's page-table A/D side effects.

### Measured native memory profiles

Both CPUs executed the same explicit x87 assembly and 188 fault/profile cases. This is a measurement of those CPU/environment pairs, not a promise about every implementation with the same vendor string.

| Condition | AMD `00a10f11`, Linux | Intel `000806c1`, WSL2 | Skrillex guest contract |
| --- | --- | --- | --- |
| `FSTP m80`, empty ST0, IM=0, inaccessible or noncanonical destination | Address fault; FPU unchanged | No memory fault; IE/SF/ES/B set, C1 clear; no store/pop | Validate the operand first, as in the AMD observation |
| Store with split 8 or 9 and inaccessible tail; source available or empty with IM=1 | `#PF`; no destination bytes written | `#PF`; first eight bytes written, FPU unchanged | No partial guest RAM or staged A/D commit |
| Prior unmasked exception pending | `#MF` before operand fault | `#MF` before operand fault | `#MF` before operand access |
| Totals in the observation matrix | 0 suppressed accesses, 0 partial writes | 24 suppressed accesses, 12 partial writes | Exact guest transaction controls asserted separately |

Intel SDM Volume 3A's *Guaranteed Atomic Operations* section permits x87 accesses larger than a quadword to use multiple memory operations and permits completed subaccesses to remain visible when another faults. It does not require a partial store. The guest's complete staging therefore chooses an allowed stronger memory behavior; this is not a claim of guest SMP atomicity. The general simultaneous-exception table also leaves ordering within an execution-exception class implementation dependent. Neither its FSTP listing nor the recorded CPUs supports the old universal claim that a new empty-stack exception always follows destination faults. The guest declares its explicit memory-first selection under its own CPUID vendor identity.

The native oracle now checks two exact measured profiles. It does not accept either outcome opportunistically: the Intel profile requires all 24 suppressed accesses and exactly the first-eight-byte changes in all 12 applicable cases, with every other byte unchanged. Its output says `guest_contract=separate`. `--guest-contract` retains the exact guest expectation and still fails on the Intel empty-store case; that negative control is preserved. The AMD profile reports `guest_contract=matched`. Defined C1/status/TOP/tags/payloads are checked; undefined C0/C2/C3 are excluded.

Native probes ran in Linux userspace and did not read CR0 directly. Successful x87 instructions and native `#MF` delivery provide execution context; explicit EM/TS and deferred-exception combinations are guest controls, not a claim that userspace changed host CR0. Intel ran under WSL2 kernel `6.18.33.2-microsoft-standard-WSL2`. Complete CPU identities, native opcode disassembly and logs are sealed in the packet.

The family supports normal 64-bit ModRM/SIB/RIP-relative addresses and FS/GS bases. REX.B/X extend address registers; REX.W/R do not change the x87 operand width or opcode extension. FS/GS override the default data segment. RSP/RBP bases select SS, while R12/R13 select DS despite sharing low encoding fields. Noncanonical addresses, including an operand whose final byte crosses the canonical boundary, deliver `#SS(0)` for SS operands and `#GP(0)` otherwise. Frames save the faulting RIP and RF. Native RSP/RBP/R12/R13/FS probes confirm the segment distinction on the tested host.

The prepared profile continues to refuse operand-size/address-size and LOCK/REP prefixes for this family. RFLAGS.AC is rejected by the system-state contract; this patch does not implement `#AC`.

## Metadata qualification

The runtime records the operation's instruction pointer, effective data address, selectors and x87 opcode when an instruction completes or records a deferred arithmetic exception. This retains the existing guest metadata model and is asserted by guest tests, including high FS addresses and segment selection.

The AMD host reported `AuthenticAMD`, signature `00a10f11`, and CPUID.7.0:EBX `f1bf07ab`; FDP_EXCPTN_ONLY and ZERO_FCS_FDS were both zero. Its observed FOP update behavior nevertheless differed from the retained Intel-style guest model: the probe recorded an opcode on unmasked exceptions and zero after the tested successful/masked operations. Metadata equality is excluded from the common numerical oracle. The raw observation remains in `research/native-load-probe.stdout`. This is a qualification boundary, not a silent adjustment of expected output to the host.

## Validation and independent review

The packet is `docs/evidence/p1-x87-memory-values-20261218/`. Its final manifest and verifier pin input hashes, command records, semantic digest, counts, independent review and ARM receipt.

| Evidence | Coverage |
| --- | --- |
| AMD64 value corpus | 8,960 cases per execution mode: four families, raw value edges/random samples, every TOP, full/empty conditions, IE/DE masks, all valid precision and rounding modes |
| Guest controls | 1,049 cases per mode: every split offset, page/backing/MMIO failures, exception priority, address forms, deferred exceptions, truncated fetch/NX, PTE aliases, code-cache invalidation and AC refusal |
| Additional native comparisons | 56 address-form cases reuse the numerical AMD64 oracle |
| Native fault oracle | Original 164-case AMD contract retained; final 188-case exact AMD and Intel profiles, including 24 noncanonical store cases and measured partial-store/suppression differences |
| Host builds | Fresh O2 and O0; ASan/UBSan; related MMX transfer, SSE move, FX-control, system-stack and carry regressions |
| Independent review | `softfloat_recovery`: GCC14.2 O3, strict aliasing and Werror; all three x87 targets pass; four numerical assembly paths inspected. A separate 18-artifact review validates the final native-profile lifetime, returning RSP/base wrappers and strict memory expectations |
| ARM qualification | Versioned attempt 02, 22 successful commands, 101.13 seconds. AArch64 reference and translated modes each pass 8,960 values and 1,049 controls; related MMX/SSE/FX regression checks and three default object comparisons pass |

Value digest: `ba72b97764968f6663214140ef0328241e9bca256c73fc8d3f80c62dc1785d56`. ARM execution reproduced it in both reference and translated modes. Default-disabled targets reject the new instruction forms and keep CPUID.FPU absent. Default `x64_run.c`, `x64_lift.c` and `x64_cpuid.c` objects compare byte-for-byte with the baseline when compiled with identical source basenames. The interrupt helper intentionally adds zero-error-code SS/GP entry support; its object is excluded from that parity claim.

Qualification failures are retained. The initial LeakSanitizer exit came from the host's ptrace restriction; ASan/UBSan passed with only leak detection disabled. An initial object comparison used different source basenames and thus different ELF STT_FILE symbols; the corrected comparison passed without a production change. Independent GCC14 exposed the `longjmp` test warning; the follow-up commit resolves it without disabling a warning. The first WSL qualification then stopped at its native fault oracle before executing ARM: it had incorrectly treated the AMD memory profile as universal. That entire failed packet remains sealed. Separate 188-case observations established both CPU profiles before the test-only correction and fresh ARM retry. The successful retry uses the same production code. See `qualification-notes.json` and the original streams.

## Remaining x87 work before an FPU claim

The next lane is a portable ext80 arithmetic backend with raw significand/exponent inputs, actual CW precision/rounding/masks, new exception flags, and a rounded-up/C1 result. Architectural register selection, TOP/tag handling, instruction pointers, memory transactions and commit suppression stay in the dispatcher. Numeric evaluation success does not authorize an instruction commit: unmasked pre-result and post-result exceptions need distinct rules.

| Remaining family | Required closure |
| --- | --- |
| ADD/SUB/reverse SUB/MUL/DIV/reverse DIV/SQRT | Register and memory forms, destination variants and pops; all classes, PC/RC, masks, stack faults, denormal inputs and wrapped overflow/underflow results |
| Compare/test/examine | Ordered and quiet NaN rules; condition-code and EFLAGS variants; pop counts; empty-stack behavior |
| Integer and real conversions | FILD/FIST/FISTP/FISTTP as applicable, binary32/64 stores, rounding-to-integer, exact exception and store/pop suppression |
| Register/stack/value operations | Complete FLD/FST/FSTP/FXCH, free/TOP operations, conditional moves, constants, sign/absolute and stack-fault behavior |
| Environment and control | Complete save/load environment variants, reset/clear/wait interaction, metadata consistency, deferred exceptions, control-word legality and state-image round trips |
| Remaining numerical operations | Remainder, scaling, extraction and transcendental families with an explicit numerical and exception contract |
| Encoding and system contract | Valid prefix/address forms, all supported guest modes, required fault priorities and task-state interaction; whole-baseline tests after integration |

This is a closure queue, not evidence that these families already work. The original kernel's honest-CPUID rejection must be addressed by implemented and qualified behavior before changing feature advertisement.

## Primary references

- Intel, *64 and IA-32 Architectures Software Developer's Manual*, Volume 2A, FLD and FST/FSTP: https://www.intel.com/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-2a-manual.pdf
- Intel, *Architecture Instruction Set Extensions Programming Reference*, CPUID.7.0 EBX metadata-deprecation bits: https://cdrdv2-public.intel.com/859029/319433-058-architecture-instruction-set-extensions-programming-reference.pdf
- Intel, *Software Developer's Manual*, Volume 3A, Guaranteed Atomic Operations (x87 accesses larger than a quadword): https://cdrdv2-public.intel.com/874240/325462-090-sdm-vol-1-2abcd-3abcd-4.pdf
- Intel, *Software Developer's Manual*, Volume 3A, §6.9/Table 6-2, priority within execution-exception classes: https://www.intel.fr/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-3a-part-1-manual.pdf
- AMD, *AMD64 Architecture Programmer's Manual*, Volume 1, x87 state and exceptions: https://www.amd.com/content/dam/amd/en/documents/processor-tech-docs/programmer-references/24592.pdf
- Binutils maintainer's default-segment correction and test, 2012-08-07: https://ecos.sourceware.org/ml/binutils/2012-08/msg00121.html

Native observations and emulator results are sourced to the sealed local command streams, not inferred from those manuals.
