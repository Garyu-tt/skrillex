# SHLD / SHRD — resolved legacy count and flag semantics

Status: reference note for the bounded 16/32-bit legacy batch in PR #2059. This resolves the count/flag questions against Intel's published instruction reference; it is not implementation or execution evidence.

## Count handling

For the selected legacy 16/32-bit operand-size forms, both immediate and CL count forms use the low five count bits (count & 0x1f). This is an operand-size rule, not a claim that the instruction executes only outside long mode: in 64-bit mode, the default operand size is 32 bits and an operand-size override selects 16 bits; those forms still use the five-bit count mask. REX.W 64-bit forms are excluded from this batch. The source of the count does not change this mask.

- Effective count 0: no operation; destination and flags are unchanged.
- 16-bit operand, effective count 1..16: defined result path.
- 16-bit operand, effective count 17..31: destination result and all six arithmetic flags (CF, OF, SF, ZF, AF, PF) are undefined.
- 32-bit operand: the five-bit effective count is always 0..31, so the greater-than-operand-width case does not occur.
- Do not model the 16-bit undefined range as a deterministic zero, masked-to-15 result, or host-language shift.

This applies to both SHLD and SHRD, and to both imm8 and CL forms in the selected legacy scope.

## Defined flag behavior

For a nonzero, defined count:

- CF receives the last bit shifted out of the destination.
- SF, ZF and PF are derived from the resulting destination.
- OF is defined for count 1 (sign change); for counts greater than 1 it is undefined.
- AF is undefined whenever a shift occurs.
- For count 0, flags are not affected.

The implementation must preserve the project's explicit undefined-state representation. It must not synthesize stable values for undefined flags.

## Scope exclusions

This note does not authorize 64-bit forms, REX.W behavior, VEX/EVEX encodings, APX forms, or changes to CPUID exposure. Those require separate mode-specific contracts and evidence.

## Acceptance implications

Add paired immediate/CL tests for effective counts 0, 1, 15, 16, 17, 31, and raw values whose low five bits produce those counts. For 16-bit count 17..31, assert the project's undefined-state contract rather than a guessed numeric result. For count 0, assert byte-for-byte preservation of destination and arithmetic flags. For count 1, compare defined OF and CF behavior against an independent x86 oracle.

A form is not verified until decode, reference semantics, native differential evidence where available, Host sanitizer, AArch64/QEMU execution and Switch build all cover the exact encoding. QEMU execution is not physical Switch qualification.

## References

- Intel SDM, SHLD: https://intel.github.io/SDM/instruction/SHLD.html
- Intel SDM, SHRD: https://intel.github.io/SDM/instruction/SHRD.html
- Intel SDM combined PDF: https://cdrdv2-public.intel.com/835781/325462-sdm-vol-1-2abcd-3abcd-4.pdf

Reviewed 2026-12-30. The Intel reference states a five-bit count mask for non-64-bit forms, undefined result when count exceeds operand size, no flag changes at count zero, CF/SF/ZF/PF behavior for nonzero defined counts, OF defined for count one, and OF/AF undefined for larger shifts.
