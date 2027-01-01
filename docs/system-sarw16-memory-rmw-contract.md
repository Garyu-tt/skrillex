# System SARW16 memory read-modify-write contract

This is the narrow implementation and validation contract for issue #218. It does not claim the instruction is implemented or that Linux replay advances.

## Exact target

Encoding: `66 41 D1 7C 24 1C`

Decode as a System-mode 16-bit memory `SAR word ptr [r12 + 0x1c], 1`. The implementation must not broaden the D1 group beyond this operation.

## Decode and address formation

- Require operand-size override 0x66 and extended base register R12.
- Decode ModRM/SIB/displacement exactly; effective address is based on R12 plus disp8 0x1c.
- Reject register operands for this narrow path.
- Preserve the original instruction bytes and consumed length on decode failure.
- Do not add LOCK support, MMIO support, segment overrides, or unrelated D1 group operations.

## Staged memory operation

The operation is a checked read-modify-write, not a sequence of partially visible writes.

1. Decode and validate the complete instruction and effective address.
2. Validate the 16-bit read range and write permission before architectural state mutation.
3. Read the original 16-bit little-endian value.
4. Compute the arithmetic result and defined flags.
5. Validate/commit the write through the existing System flat-memory contract.
6. Publish architectural register/flag/PC changes only when the operation commits.

On any failure, do not publish a partial register, flag, PC, or memory update. Reuse existing RAM access and page-fault paths; do not bypass permissions with direct host pointer writes.

## Architectural flags

For a one-bit arithmetic right shift of a 16-bit value:

- Result is sign-preserving arithmetic shift right by one.
- CF receives original bit 0.
- OF is cleared for count 1.
- SF and ZF derive from the 16-bit result.
- PF is even parity of the low result byte.
- AF is undefined; tests must not demand a stable AF value.
- DF and all non-arithmetic flags are preserved.

Keep architectural RFLAGS assertions separate from the project's internal USIR flag representation. Use the defined-flags mask `0x8c5` when comparing the native reference cases.

## Required test vectors

Use the native x86-64 reference cases recorded in issue #218:

| Input | Result | Defined arithmetic flags |
|---:|---:|---:|
| 0x0000 | 0x0000 | 0x044 |
| 0x0001 | 0x0000 | 0x045 |
| 0x8001 | 0xc000 | 0x085 |
| 0x8000 | 0xc000 | 0x084 |
| 0xffff | 0xffff | 0x085 |
| 0x7fff | 0x3fff | 0x005 |
| 0x0002 | 0x0001 | 0x000 |

The fixture must use the exact R12/SIB/disp8 addressing form and verify:

- R12 and all unrelated GPRs remain unchanged.
- Bytes immediately before and after the 16-bit target remain unchanged.
- A denied write does not modify memory or architectural state.
- Cross-page and MMIO targets fail through the established access contract.
- Page accessed/dirty behavior matches existing System memory semantics.

## Qualification sequence

1. Focused host regression and existing x64 lift tests.
2. Host sanitizer build where supported.
3. ARM64/QEMU execution of the same fixture.
4. Switch-target build.
5. Exact Linux replay using the original diagnostic workload; record the actual stop bytes or the init marker.
6. Report replay advancement separately from instruction-level correctness. Do not claim boot success from a passing unit test.

## Explicit exclusions

No LOCK prefix, MMIO, arbitrary segment override, count-generalization, unrelated shift group expansion, kernel modification, or claims of physical Switch success without corresponding evidence.
