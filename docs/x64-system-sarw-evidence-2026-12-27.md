# System SARW hosted evidence snapshot — 27 December 2026

This record separates successful hosted workflow runs from architectural correctness, full ISA compatibility and physical-device qualification. It does not claim that the experimental SARW path is merged into `main`.

## Candidate and workflow evidence

| Candidate | Exact head | Workflow | Run | Result |
|---|---|---|---:|---|
| Acceptance matrix, Draft [#1935](https://github.com/Garyu-tt/skrillex/pull/1935) | `d99114e0104c30e8c7b203459edad475b2ba6221` | Skrillex factory evidence intake | [52114772509](https://github.com/Garyu-tt/skrillex/actions/runs/52114772509) | success |
| Acceptance matrix, Draft [#1935](https://github.com/Garyu-tt/skrillex/pull/1935) | `d99114e0104c30e8c7b203459edad475b2ba6221` | Skrillex Universal | [52114772546](https://github.com/Garyu-tt/skrillex/actions/runs/52114772546) | success |
| PR trigger update, Draft [#1934](https://github.com/Garyu-tt/skrillex/pull/1934) | `d936de88516c0e36dc0a2d070f9e178acf5cb0b7` | Skrillex factory evidence intake | [52110876084](https://github.com/Garyu-tt/skrillex/actions/runs/52110876084) | success |
| PR trigger update, Draft [#1934](https://github.com/Garyu-tt/skrillex/pull/1934) | `d936de88516c0e36dc0a2d070f9e178acf5cb0b7` | Skrillex Universal | [52110876086](https://github.com/Garyu-tt/skrillex/actions/runs/52110876086) | success |

These are workflow results associated with the exact PR heads shown. They establish that the named workflows completed successfully for those candidates; they do not independently prove every SARW matrix row unless the corresponding job logs and test output identify that row.

## Scope boundaries

| Layer | What the recorded evidence can establish | What it cannot establish |
|---|---|---|
| Documentation | Acceptance cases and required evidence fields are specified | Decoder, USIR, MMU or runtime correctness |
| Factory Evidence Intake | The repository's evidence-shape workflow accepted the candidate | Physical hardware behavior or complete ISA coverage |
| Skrillex Universal | The configured universal workflow completed successfully | A test row not actually executed by its jobs; physical Switch qualification |
| Host C regression | Only the exact tests and host configuration in the run logs | AArch64 behavior or physical Tegra behavior |
| AArch64/QEMU | Only the exact target/harness cases in the run logs | Physical Switch qualification |
| Physical Switch | Requires a separately pinned device/build/image and reproducible transcript | Must not be inferred from hosted CI |

## Outstanding acceptance requirements

1. Record the exact tested executable, compiler/toolchain, build flags and test command for each SARW case.
2. Map each matrix row to a named test and a workflow job; mark unexecuted rows `NOT RUN`, not PASS.
3. Preserve before/after snapshots for RAM, GPRs, flags/defined-mask, RIP, PTEs, MMIO counters and interrupt-flow counters where applicable.
4. Keep host, AArch64/QEMU and physical Switch results as separate evidence classes.
5. Require exact-HEAD reruns after any decoder, lifter, USIR, memory transaction or fault-delivery change.
6. Do not interpret this evidence ledger as approval to merge Draft PRs or as a claim of complete x86-64 compatibility.

## Current integration boundary

The audited default branch is `main` at `13329ba2c71e5426b38ec23ffb3aaf704df6efc2`. The SARW acceptance matrix remains an unmerged Draft proposal. The ledger itself is documentation-only and intentionally records no unverified runtime result.
