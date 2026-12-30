# SHLD / SHRD — family acceptance contract

Status: implementation plan for the next bounded ISA batch under issue #241. This is not evidence that any form is decoded, lifted, or executable.

## Scope

Implement the documented IA-32 legacy forms of double-precision shifts:

| Instruction | Opcode map | Operation |
|---|---|---|
| SHLD r/m16, r16, imm8 | 0F A4 /r ib | Shift destination left, fill low bits from source |
| SHLD r/m32, r32, imm8 | 0F A4 /r ib | Same, 32-bit operand |
| SHLD r/m16, r16, CL | 0F A5 /r | Count from CL |
| SHLD r/m32, r32, CL | 0F A5 /r | Count from CL |
| SHRD r/m16, r16, imm8 | 0F AC /r ib | Shift destination right, fill high bits from source |
| SHRD r/m32, r32, imm8 | 0F AC /r ib | Same, 32-bit operand |
| SHRD r/m16, r16, CL | 0F AD /r | Count from CL |
| SHRD r/m32, r32, CL | 0F AD /r | Count from CL |

The destination is r/m; the source is the ModR/M reg field. Decode must preserve register-vs-memory form, operand width, effective address, source register and count source. The initial batch is legacy 16/32-bit only. Do not silently include 64-bit forms, VEX/EVEX variants, or unsupported execution modes.

## Count and result contract

- Apply the architectural count mask for the selected operand-size family before evaluating the operation.
- A zero effective count leaves destination and flags unchanged.
- For 16-bit operands, effective counts greater than 16 require the documented undefined-result handling used by this project; do not invent a deterministic architectural value.
- For 32-bit operands, count masking and the resulting zero/nonzero cases must match the source ISA contract.
- SHLD result: (destination << count) | (source >> (operand_bits - count)).
- SHRD result: (destination >> count) | (source << (operand_bits - count)).
- Truncate to the destination width. Avoid undefined host-language shifts when count is zero or at/above the width.
- CF is the last bit shifted out of the destination for architecturally defined nonzero counts.
- OF is defined only for count one; preserve the exact documented formula separately for SHLD and SHRD.
- SF, ZF and PF derive from the result when defined. AF is undefined. For undefined flag/result cases, use the repository's explicit undefined-state contract rather than fabricating a stable flag value.
- Preserve all unaffected guest registers and flags. A count of zero must not accidentally update flags in USIR or native lowering.

Before implementation, verify these details against the pinned Intel SDM and the project's existing undefined-flag policy. Do not infer semantics from the mnemonic or host C shift behavior.

## Encoding and prefix matrix

Generate positive and negative fixtures for:

- 16-bit default and 32-bit default operand sizes;
- 66h operand-size override;
- immediate-count and CL-count opcode variants;
- ModR/M register destination and memory destination;
- register source distinct from destination and source/destination alias cases;
- SIB and displacement addressing, including signed disp8 boundaries;
- REX presence in compatibility/long-mode paths only where legal for the selected profile;
- truncated opcode, ModR/M, SIB, displacement and immediate tails;
- illegal LOCK prefix and unsupported/duplicate prefix combinations;
- unsupported 64-bit or mode-specific forms returning the project's explicit decode/fault result.

The decoder must consume exactly the bytes belonging to each accepted form. Every rejected form must leave architectural state and memory unchanged.

## Semantic and memory tests

For each accepted form, test:

1. Counts 0, 1, operand width minus one, operand width, and masked boundary values.
2. Destination/source patterns: zero, all ones, sign bit only, alternating bits, carry-out at each relevant edge.
3. Both SHLD and SHRD with source/destination aliasing and distinct operands.
4. All defined flags against an independently written reference model.
5. Undefined flags/results against the repository's explicit undefined-state contract.
6. Register upper-bit preservation for 16-bit writes and correct zero/sign behavior for 32-bit writes under the active execution mode.
7. Memory read/write permissions, unmapped memory, page boundary and cross-page faults.
8. A faulting memory destination performs no partial write and does not commit flags/registers.
9. Memory destination read-modify-write metadata is explicit; no accidental MMIO callback or device side effect occurs before the access contract allows it.

## Translation pipeline

The batch is complete only when all stages agree:

- Decoder emits a typed descriptor with opcode form, width, destination, source, count source, address and prefix legality.
- Lifter emits explicit source/destination/count dependencies and flag effects.
- Reference executor matches an independent x86 oracle for defined state.
- AArch64 lowering either emits a verified sequence or selects a correct bounded helper. Unsupported forms fail closed before mutation.
- Generated code preserves guest state and follows the project's executable-memory/cache invalidation contract.
- Host and AArch64/QEMU differential fixtures cover every accepted form ID.
- CPUID/feature exposure does not claim instructions outside the qualified guest profile.

Do not mark a family “verified” because decode succeeds or because only the reference executor passes. Record per-form status: missing, partial, implemented-unverified, verified for exact fixtures, or unsupported-by-design with explicit behavior.

## Required evidence

- Strict C11 build and focused x64 regression.
- Native x86 differential oracle where available, with deterministic synthetic operands.
- Reference-vs-AArch64 generated execution on QEMU.
- ASan and UBSan on Host regression.
- Switch NRO build and artifact publication.
- Exact commit SHA, accepted form IDs, rejected form IDs, target profile and commands in the evidence record.

A successful QEMU test is not a physical Switch CPU capability probe. A Switch build is not proof that the generated instruction executed on hardware. Do not claim the complete family until every listed legal form is either implemented and evidenced or explicitly excluded by the guest profile with correct fault behavior.

## Implementation order

1. Add independent reference semantics and generated form IDs.
2. Add decoder support and truncation/prefix rejection.
3. Add USIR semantics and flags.
4. Add AArch64 lowering/helper and differential execution.
5. Add memory fault and RMW atomicity tests.
6. Run full Universal and Factory gates.
7. Update docs/isa-coverage.md only with exact accepted evidence.

## Open questions to resolve before code

- Confirm the exact count mask and undefined-count treatment for each execution mode against the pinned Intel SDM.
- Confirm OF formulas and undefined flag propagation in the current USIR model.
- Confirm the translator's supported legacy/long-mode profile and REX legality.
- Confirm whether any existing shift helper can be safely generalized without changing already-qualified group-2 behavior.
