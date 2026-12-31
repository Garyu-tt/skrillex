# AArch64 emitter capability contract

This document records the explicit opcode gates in `source/aarch64_emit.c` on the revision where this document is introduced. It is a source-derived contract, not a claim that every admitted instruction form is complete or that every optional Arm feature is available on Tegra X1.

## Two different entry points

The emitter exposes two distinct support predicates. They must not be conflated:

- `skr_aarch64_opcode_is_supported` is the scalar value-returning emitter used by the freestanding AMD64/PE32+ translation path.
- `skr_aarch64_machine_opcode_is_supported` is the stateful `UsirMachine *` emitter used by the machine execution path.

An opcode admitted by the machine predicate is not automatically admitted by the scalar predicate. The preflight path validates the complete USIR program and rejects an opcode/type combination outside the selected entry point before emitting code.

## Scalar emitter allowlist

The scalar entry point currently admits:

| USIR opcode | Contract boundary |
|---|---|
| CONSTANT | Scalar integer constant; only i32/i64 |
| IADD / ISUB / IMUL | Scalar integer arithmetic; only types accepted by scalar preflight |
| IAND / IOR / IXOR | Scalar integer bitwise operations |
| ZERO_EXTEND / SIGN_EXTEND | Scalar integer extension |
| RETURN | Scalar function return |

All other opcodes are rejected by this entry point. In particular, memory, guest register/flag state, shifts, comparisons, conditional control flow, dispatch, floating point, vectors and atomics are not implied by the scalar whitelist.

## Stateful machine emitter allowlist

The machine entry point currently admits:

- CONSTANT
- GET_REGISTER / SET_REGISTER
- GET_REGISTER_SLICE / SET_REGISTER_SLICE
- GET_FLAG / SET_FLAG / UNDEFINE_FLAG
- SET_FLAG_IF / UNDEFINE_FLAG_IF
- IADD / ISUB / IMUL / IAND / IOR / IXOR
- SHL / LSHR / ASHR
- ICMP_EQ / ICMP_ULT / SELECT
- ZERO_EXTEND / SIGN_EXTEND
- CARRY_ADD / OVERFLOW_ADD / OVERFLOW_SUB / AUX_CARRY / PARITY8
- EXTRACT_BIT
- LOAD / STORE
- DISPATCH / DISPATCH_IF

This list is only the opcode-level preflight gate. Each instruction is still subject to operand count, value type, width, register, memory, control-flow and frame-budget validation. An allowlisted opcode with an unsupported type or malformed operands must fail closed.

## Target profile and architectural constraints

The intended physical target is the Switch Tegra X1 Cortex-A57, not a generic recent AArch64 CPU. Do not infer LSE, SVE, pointer authentication, or any other optional extension from the AArch64 architecture name. Generated code must use the baseline instructions guaranteed by the selected target profile, or a reviewed helper sequence with the same architectural behavior.

The emitter's C implementation being compiled for AArch64 is not proof that the emitted guest code uses only the physical target's guaranteed instruction set. The emitted instruction words and any assembler-generated helpers must be checked against the selected target profile.

## Evidence required when extending a whitelist

For each newly admitted opcode or type/width combination:

1. Add a positive USIR program and assert exact emitter status, output bounds and deterministic instruction bytes.
2. Add negative cases for unsupported widths, malformed operands, invalid SSA values, register/frame exhaustion and memory bounds where relevant.
3. Execute emitted code under AArch64 Linux/QEMU against the portable USIR reference executor, comparing registers, flags and memory.
4. Run ASan/UBSan on host-side validation and emission.
5. Inspect the emitted instruction stream against the Cortex-A57 baseline profile; reject accidental optional-extension use.
6. Record the exact opcode, type, width, operand and control-flow forms covered. Do not promote an entire x86 mnemonic or XED class from one successful form.
7. Keep the native NRO build gate separate from physical Switch execution evidence.

## Explicit non-claims

This allowlist does not establish complete x86 semantics, complete AArch64 lowering, multi-vCPU atomicity, MMU correctness, all memory-ordering cases, or physical Switch execution. The source ISA inventory, USIR schema, emitter whitelist, generated code tests and hardware capability probe are separate evidence layers.
