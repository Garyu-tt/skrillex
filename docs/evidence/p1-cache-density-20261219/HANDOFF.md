# Dense fixed native cache: inherited candidate recovery

This recovers the unfinished `candidate/cache-density-20261218` worktree at
`749b1fb1e3109be339d58df19fc7ae0270c4f6d3`. The original worktree is untouched;
its four modified files and four untracked files were copied byte for byte.
The exact original patch, untracked archive and per-file hashes remain in
`build/inherited-density-original`; `qualification.json` records their origin.

## Implementation boundary

`SKR_X64_FIXED_CACHE_DENSE` is an explicit experimental option. It requires the
existing fixed, two-way, hosted-test arena profile. No default target enables
it, and this source change does not select a runtime or modify a guest image.

The same 8,388,608-byte raw mapping contains 1,536 code slots of 4,096 bytes,
one uncached 65,536-byte overflow buffer, 1,536 metadata entries of 1,096 bytes,
and 768 replacement bytes. The complete layout is 8,041,216 bytes. Metadata
and victim state reside in the mapping instead of growing the static slot
array. Compile-time alignment, geometry and total-size assertions seal the
layout. Existing core memory admission budgets are unchanged.

An emission exceeding one small slot retries in the overflow buffer, preserving
the prior 64 KiB admission ceiling. It is never published as a cache entry.
The emitter's size refusal occurs before output writes. Every new executable
emission still takes the ordinary synchronization path; reused blocks retain
the existing PE check. The private session storage base prevents a caller's
mutated `session.arena` from redirecting metadata cleanup.

Fresh executable-byte checks, page walks, A/D updates, MMU faults, guest memory
and retirement semantics are unchanged. A larger working set can retain more
short blocks, but a hot block exceeding 4 KiB loses cached reuse and requires
two emission attempts on each execution. This is a deliberate tradeoff, not a
universal speed claim. The retained S34 synchronization samples were useful
for selecting a candidate size; they are not a complete code-size histogram.

## Recovered tests and added qualification

The inherited host layout controls compare actual AArch64 emitted bytes at
the first and last slot, overflow, refusal above 64 KiB, disjoint metadata,
and a controlled 384-PC capacity sequence. Their counters describe that
sequence only. Native controls compare the same guest against Reference,
including registers, flags, code/data memory, page tables and retirement.

The recovery adds native execution through every slot using ordinary guest
PTE aliases, with exact PC/fallthrough and cross-call reuse checks. It also
adds `tests/check_x64_fixed_cache_density.py`, which retains all commands,
logs, binary/source hashes and completion state in a fresh output directory.

The checker has two explicit modes:

- `--mode host`: layout/emitted-byte/session controls and default-object
  identity. It explicitly reports that generated AArch64 code was not run.
- `--mode aarch64`: Cortex-A57 cross-builds, actual generated-code execution
  under QEMU, and the existing SMC, prefix/NX/PTE/A-bit, concurrent lease and
  invalid arena controls in both wide and dense geometry. This is not a
  physical Nintendo Switch run or a Linux boot.

Both modes require an exact baseline source directory and a new output
directory. The checker refuses optimized Python so its assertions cannot be
disabled. Each run is bounded; no device, serial port, shared guest runtime
or current S34 process is accessed.

The host gate passed eight commands in `build/density-recovery-host-01`.
The macro-absent runner object is byte-identical to the original baseline.
The AArch64 gate finished under the laptop's `p0/p1-density-643a-01`, with all
606 package manifest entries verified before launch. The corrected exact
source `2870417227d99848db22d2e9563114bd91fc5431` passed all 25 commands in
`gate-arm-02`. GCC 15.2.0 and QEMU 10.2.1 executed the Cortex-A57 controls.
The 97,048-byte macro-absent AArch64 runner object is byte-identical to the
baseline, SHA256 `9d4349d31e36be65cbefcef93589c393f9ec8d97a8b0130b96c8c916356b99b9`.

The first ARM attempt exposed a defect in the inherited test fixture: the
session rejection case omitted a mapped LAPIC, so system-configuration
validation rejected the call before the intended arena check. Commit
`2870417` adds the ordinary mapped LAPIC and preserves the expected arena
refusal and unchanged guest-state assertions. It changes no production code.
The failed attempt and the successful fresh gate are both retained.

Actual native controls confirmed every dense slot, 1,536 cold emissions and
3,072 cross-call hits. The 384-PC controlled working set executed 49,153 guest
instructions in both geometries. Dense used 384 emissions and 24,192 hits;
wide used 24,576 emissions and zero hits. For the deliberate 5,448-byte block,
dense correctly used uncached overflow: eight executions, sixteen emitter
calls and eight synchronizations. Wide retained seven hits after one emission.
These are component controls, including the expected large-block tradeoff.

All twelve runtime stdout files are copied into `native-controls.txt`.
The 77-file complete evidence archive is retained on the laptop and in
`build/arm-evidence-02`, SHA256
`e28ae86e49f948bb1dac76e4dbaf1e005e2aec5c7b635003e0d5e31a5a1509bc`.
All fifty successful command stdout/stderr hashes and source pins were
independently checked after retrieval. The original dirty worktree's eight
file hashes still match its recovery snapshot.

An independent source review found no correctness blocker in arena bounds,
overflow publication, synchronization, ownership, fresh-fetch validation or
the existing Linux mmap adapter. No physical performance, KDE, guest frame
or original Ubuntu userspace result is claimed by this work.
