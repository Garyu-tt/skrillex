# System SARW16 split-page fault contract

This note records the narrow acceptance contract exercised by the System-mode
`SARW16 m16,1` regression. It is not a claim of general x86 paging
compatibility.

## Not-present first leaf

For a 16-bit read/modify/write operand whose first byte is in one 4 KiB page
and whose second byte is in the next page, when the first leaf is not present
and the second leaf is writable:

- the instruction reports the page fault at the first operand byte;
- no instruction retires and RIP does not advance;
- GPRs, RFLAGS and defined-flag metadata remain unchanged;
- both leaf entries remain byte-for-byte unchanged (in particular, the
  later writable leaf must not acquire Accessed or Dirty);
- neither operand byte is modified.

The test then restores the missing mapping and retries the same instruction.
The retry must retire exactly one instruction, advance RIP by the six-byte
encoding, produce the expected 16-bit result, and publish Accessed and Dirty
on both writable leaves.

## Scope and evidence

The executable regression is
`verify_sarw_memory()` in
`tests/x64_system_mmu_controls_regression.c` and runs through the
existing reference/native mode matrix. The corresponding change is tracked
in [PR #2177](https://github.com/Garyu-tt/skrillex/pull/2177).

This contract is deliberately limited to a not-present **first** leaf. Do not
reuse its no-A/D expectation for a protection fault or a backing-memory fault:
those paths have distinct page-walk and fault-publication semantics and need
their own evidence. A passing test does not establish physical Switch
execution or arbitrary Linux guest compatibility.
