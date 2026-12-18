# CPU component integration after the physical S31 panic

## Result and scope

The continuation integrates the qualified CMPXCHG8B, MMX state-transfer and
FX/MXCSR control changes with the original-loader PMINUB implementation.
The production freeze is `45e46bd69d12dafd7dc7b9115c1d99784091ab31`, tree
`a2ea67534a990e1bff5e39f238607bbbe426ef1e`. The following related-test correction
changes no production instruction, CPU feature bit or guest file.

The original glibc classifier still reports ISA level zero and rejects the
libc requirement of baseline level one. Actual leaf-1 EDX is `0000a170` in the
default build and `0000a171` in the historical partial-x87 diagnostic profile.
Only the independently qualified CX8 bit was newly admitted. MMX, FXSR, SSE
and SSE2 remain unadvertised. The historical partial-FPU override is not proof
of a complete x87 contract and must not be used as full-baseline acceptance.

## Integration decisions

| Component | Original reviewed commit | Integrated commit | Boundary |
| --- | --- | --- | --- |
| MMX transfers and FNSAVE tag reconstruction | `d788e24` | `69ce398` | Diagnostic transfer subset; MMX feature remains absent. |
| CMPXCHG8B and CX8 | `bc4f213` | `df2af62` | Serialized single-vCPU long-mode System execution; no CX16 or guest-SMP claim. |
| CMPXCHG8B qualification and CI | `23a6f72` | `48bb943` | Exact component source and result seals retained. |
| Legacy FXRSTOR and MXCSR load/store | `bb3ab26` | `45e46bd` | Diagnostic controls; no FXSR/SSE promotion. |

Existing opcode numbers were preserved. MMX and FX values were appended after
PMINUB, and control checks explicitly classify their families. In particular,
the old contiguous XMM range was not extended through the adjacent MMX
opcodes. Makefile conflicts retained every contributing test target.

## Checks and the related-test correction

The first integration run passed nine programs covering PMINUB, MMX transfers,
the unchanged stock ISA classifier, CMPXCHG8B, CPUID and paged execution.
After FX integration, ten of the eleven selected programs passed. The older
SSE suite still classified newly supported MMX transfer and PMINUB memory
bytes as unsupported. Its failing outputs are retained.

Five old unprefixed transfer witnesses were moved to positive MMX controls.
They execute with OSFXSR disabled, check the shared x87/MMX bank and verify
that XMM, MXCSR, GPRs, flags and unrelated memory are preserved. The old
`66 0f da 00` witness now checks unsigned PMINUB memory execution with
signedness-sensitive data. Unsupported encodings retain their refusal
checks, which now report the exact failing bytes. The entire SSE suite then
passes, including its original physical/alpine/Ubuntu code witnesses,
control checks and memory-transaction tests.

Raw builds, all intermediate failures, the passing follow-up and hashes are
preserved in [the integration evidence](evidence/p1-cpu-integration-20261218/).
The production source is unchanged by the test correction. Independent
component AMD64 oracles and AArch64 qualification remain in the individual
MMX, CX8 and FX packets; those are not retroactively called a whole integrated
physical run. A dedicated workflow now builds and executes the combined
families on native AMD64 and ARM64, including positive native-execution
markers on ARM64. Its definition alone does not establish a completed CI run.

## Next boundary

Complete the remaining MMX arithmetic, x87, SSE/SSE2 arithmetic, prefix,
fault and context-state contracts before any full baseline advertisement.
SoftFloat foundation PR #1710 supplies an independently qualified arithmetic
component; guest decoder/executor integration is separate work. Neither
these component passes nor host arithmetic concurrency proves guest SMP,
KDE, guest rendering or hardware acceleration.
