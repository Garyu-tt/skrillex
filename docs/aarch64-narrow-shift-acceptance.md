# AArch64 narrow-shift acceptance boundary

Status: implementation acceptance contract for the bounded AArch64 backend. This document is not evidence that an instruction form is implemented.

## Scope

The backend must treat USIR operand width and operation as an explicit pair. Support for one narrow shift does not imply support for the other operations at the same width.

The current workstream has a qualified i16 arithmetic-right-shift path used by the bounded System SARW form. Narrow logical shifts remain outside that qualification unless a separate implementation and exact-head evidence establish them.

## Required positive evidence for i16 ASHR

- Validate the complete USIR program before writing output.
- Sign-extend the 16-bit input to the width expected by the native arithmetic shift.
- Mask the shift count according to the USIR contract before emission.
- Preserve the guest-visible 16-bit result and the upper bits of the destination register according to the register-slice operation.
- Preserve flags and their definedness exactly as the reference executor specifies.
- Compare generated execution with the reference executor on AArch64 Linux, not only emitted instruction words.
- Include zero, one, maximum defined, out-of-range and high-bit count patterns.

## Required negative evidence for unsupported narrow forms

For i16 SHL and i16 LSHR, until explicitly qualified:

- Return SKR_AARCH64_EMIT_UNSUPPORTED_TYPE (or the more specific documented unsupported status if the public contract is changed).
- Identify the failing USIR instruction in the result.
- Do not write any byte to the caller's output buffer, including when a preceding instruction is otherwise valid.
- Do not report a partial code size as executable output.
- Keep the supported i16 ASHR fixture passing.

## Acceptance layers

| Layer | Required evidence | Does not prove |
| --- | --- | --- |
| USIR validation | Valid and invalid typed programs | Native lowering correctness |
| Emitter preflight | Exact status, failing instruction and untouched buffer | Generated execution |
| Host regression | Decoder/lifter and reference behavior | AArch64 machine semantics |
| AArch64/QEMU | Generated code agrees with reference machine state | Physical Switch behavior |
| Switch build | Target compilation and packaging | Execution on physical hardware |
| Physical device | Versioned device log and observed guest result | General compatibility beyond tested forms |

Every result must name the exact source SHA and workflow run. Evidence from a parent PR, a different stacked branch or a reference-only oracle must not be inherited as proof for a changed emitter revision. Factory intake is a structural check, not a substitute for the Universal execution jobs or independent review.

## Promotion rule

Add a new width/operation pair only with a reference model, positive execution tests, negative preflight tests, register/flag preservation checks and exact-head Universal evidence. Keep unsupported forms fail-closed until all required layers pass.
