# System-mode SARW acceptance matrix

Status: test plan for the experimental x86-64 System-mode 16-bit memory `SARW` path. This document describes required evidence; it does not claim that every row is implemented on `main` or qualified on physical Switch hardware.

## Scope

The matrix concerns a word-sized memory read-modify-write operation through the x86-64 lift, USIR execution and paged machine model. Keep these layers distinct:

- decoder/lifter acceptance proves instruction recognition and IR shape;
- reference/host execution proves the modeled operation for the selected backend;
- paged-MMU acceptance proves translation, permission and fault behavior;
- AArch64/QEMU acceptance proves the selected native execution path under that harness;
- physical Switch evidence is a separate qualification gate.

A pass at one layer must not be reported as a pass at another.

## Required cases

| Case | Setup | Required outcome | State that must be checked |
|---|---|---|---|
| Valid RAM operand | Aligned two-byte operand in writable guest RAM | One successful read-modify-write | Exact result word, RIP advances once, no unrelated GPR/flag mutation |
| Supervisor write with WP enabled | Read-only present PTE, supervisor mode, `CR0.WP=1` | Present write page fault | Operand bytes, GPRs, flags/defined mask and RIP unchanged |
| Retry after permission repair | Repeat the same instruction after granting write permission | One successful commit | Expected word, RIP advances once, leaf A/D bits match the modeled access |
| Supervisor write with WP disabled | Read-only present PTE, supervisor mode, `CR0.WP=0` | Write succeeds if the modeled x86 policy permits it | PTE permission remains unchanged; A/D updates are checked separately |
| Missing second byte | First byte mapped, second byte inaccessible | Precise memory fault; no partial write | First byte, backing page, registers, flags and RIP unchanged |
| MMIO target, WP enabled | Operand resolves to MMIO | Fail closed as non-RAM memory fault | Zero MMIO callbacks/accesses; no RAM, PTE or architectural mutation |
| MMIO target, WP disabled | Same MMIO mapping with `CR0.WP=0` | Same fail-closed non-RAM result | WP policy must not turn MMIO into RAM; zero callbacks and unchanged backing RAM |
| Interrupt-flow boundary | Configure observable guest interrupt entry/return counters | Host-side memory fault does not synthesize guest interrupt flow | Zero interrupt entries/returns and no guest exit unless explicitly specified by the machine contract |
| Truncated encoding | Test every strict prefix of the instruction bytes | Incomplete/unsupported decode | No partial instruction/value IR, no consumed bytes and no published memory access |

## Cross-mode and backend coverage

Run each applicable paged case in every supported execution mode (reference/USIR and native AArch64). Record unsupported combinations as explicit skips with a reason; do not silently omit them.

For every result, record:

- exact repository commit SHA and PR head SHA;
- compiler/toolchain and build configuration;
- test executable and command;
- execution mode and page-table setup;
- expected and observed fault status, address and access width;
- before/after snapshots for guest RAM, GPRs, flags, RIP and relevant PTEs;
- MMIO callback/access counters and interrupt entry/return counters;
- workflow URL or local log/artifact digest.

## Non-claims and release gates

- Host C regression is not AArch64/native acceptance.
- QEMU execution is not physical Switch qualification.
- A single SARW encoding is not full x86-64 instruction compatibility.
- Flat-memory tests do not establish paged-MMU, cross-page or MMIO semantics.
- A memory-fault result is not sufficient by itself: atomicity and no-progress invariants must also hold.
- Any change to decoder, IR, memory transaction or fault delivery requires the relevant matrix rows to be rerun on the exact candidate SHA.

Physical Switch claims require a separately recorded device, build, guest image digest, test transcript and reproducible observation. Do not infer them from hosted CI.
