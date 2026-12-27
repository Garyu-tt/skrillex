# System-mode 16-bit memory SAR acceptance

Status: acceptance contract for the narrowly scoped encoding 66 41 D1 7C 24 1C. It is not a claim of complete x86-64 compatibility or successful Linux boot.

## Supported form under test

- Operand: 16-bit memory word.
- Operation: arithmetic right shift by one.
- Addressing: REX.B + ModR/M + SIB + signed disp8, as encoded above.
- Memory: checked guest RAM through the System-mode paging path.
- Excluded: LOCK, MMIO, FS/GS overrides, register destination, other group extensions, immediate/CL counts, and unrelated addressing expansion.

## Architectural result and flags

For original word x, result is the 16-bit arithmetic shift of x by one. CF is original bit 0; OF is zero for count one; SF/ZF/PF are derived from the 16-bit result (PF from its low byte); AF is undefined. Preserve DF and all non-arithmetic flags. Undefined AF must be represented as undefined rather than silently asserted as a defined value.

## Atomicity contract

The operation is a read-modify-write transaction:

1. Decode the complete instruction before publishing partial IR.
2. Resolve and validate the full operand span.
3. Read the original word through checked RAM.
4. Preflight the entire write, including page-boundary and permission checks.
5. Stage paging A/D effects without exposing partial guest state.
6. Publish memory, registers, flags, and next PC only on success.

On a fault, preserve the original memory bytes, GPRs, arithmetic flags and definedness, and guest PC. Do not invoke MMIO callbacks for this form. A retry after the guest repairs permissions must execute once and publish the result.

## Required regression matrix

| Case | Expected result |
| --- | --- |
| Seven independent oracle words | Exact result and defined flag mask |
| R12 + SIB + disp8 encoding | Correct effective address and PC advance |
| Unmapped first or second byte | Fault; no partial write |
| Read-only second page | Fault; no partial write or state publication |
| Supervisor write with CR0.WP enabled | Respect page write protection |
| Supervisor write with CR0.WP disabled | Apply architectural supervisor WP semantics |
| Cross-page word write | Whole-span preflight before publication |
| MMIO-backed operand | Stop before device callback |
| Permission repaired, same instruction retried | One successful word update |
| Truncated encoding at each byte boundary | Decode failure; no partial IR |
| Reference and AArch64 execution | Equivalent result, flags, fault and PC |
| Switch-target build | Compile with the target toolchain; no hardware claim |

## Evidence requirements

For every case record exact commit, compiler/toolchain, fixture bytes, initial page-table permissions, initial guest state, expected and observed state, and process exit status. Distinguish host reference tests, AArch64/QEMU execution, Switch compilation, and physical Switch execution; none substitutes for the others.

The Linux replay gate remains separate: replay the unchanged guest input and record the exact stop bytes or observed init marker. A successful instruction fixture does not prove kernel boot.
