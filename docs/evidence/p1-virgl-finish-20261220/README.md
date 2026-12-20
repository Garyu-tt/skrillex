# Measuring Linux VirGL finish calls

`finish.patch` is an isolated opt-in experiment against Skrillex `c84b347c01184a3dbbba8d80ca5927938fd53df8`. It changes only `tools/linux/replay_gpu.c` in a temporary source copy. Leave `SKR_DIAGNOSTIC_VIRGL_FINISH` undefined for existing builds. Defining it to 1 enables the experiment. Values 0 and 2 are explicit compile-time errors.

## Attribution

`source/virtio_gpu.c` lines 265–291 copy valid backing before the mutating callback. After that callback succeeds, `end()` increments `fence_waits` and invokes the backend's `finish` even for commands without a guest fence bit. The return is checked before copying backing out. A mutation that already failed bypasses the finish call and can still increment `backend_failures`.

The diagnostic brackets exactly the assigned native finish callback. It excludes both copies and the preceding callback, including any presentation work in that callback. The measured wall interval includes fence creation, polling, scheduler delays, the 50 µs sleep requests and completion handling. An already latched restore error skips the wait, even if its value is TIMEOUT. Other TIMEOUT results at this revision reach the actual deadline branch in `tools/virgl/virtio_gpu_virgl.c` lines 264–283. A renderer create failure of `-ETIMEDOUT` maps to ERROR in this adapter. The test covers both distinctions.

The old `polls` field counts outer `replay_gpu_poll` calls. EGL's `fences` counts notifications, including an unmatched ID. Neither field divides the measured time correctly. Finish totals alone cannot identify individual submissions, GPU execution time, frame latency, FPS or input-to-display latency. Asynchronous work already done before entry, and time blocked in other renderer calls, fall outside this interval.

## Accounting and cost

The existing close line is unchanged. For an attached session the opt-in path appends one bounded `gpu-finish-stats version=1` line immediately after it, including on an unsuccessful close. Failed initialization and repeated close add no lines. Totals belong to one host object, survive device resets and clear on a new attach. There is no per-command allocation or output. The private state adds three groups of three 64-bit counters, one 64-bit skip counter, an overflow flag and a function pointer. These occupy 96 bytes including alignment on the tested LP64 layouts. Only the diagnostic private host layout moves the adapter to offset zero. An offset assertion and a backend cookie check guard the conversion. The serialized ownership contract remains mandatory.

Each non-skipped call adds two independent CLOCK_MONOTONIC reads, preserving errno. No diagnostic timestamp feeds the original timeout calculation. The native start, deadline, poll and sleep operations are untouched. The extra reads and code can perturb real scheduling. The experiment cannot promise unchanged physical timings, or protect against blocked native calls. A synthetic near-UINT64_MAX start exercises the unmodified adapter's existing deadline wrap. That timeout return is counted and its backwards diagnostic interval discarded.

For a matching pair of lines from a single attached session, check all of the following before publishing a value.

- Require `overflow=0`. Additions saturate at UINT64_MAX with a sticky overflow bit. Use a wider accumulator when adding groups offline.
- Require `success + timeouts + errors + restore-skipped == fence-waits`.
- For each group require `timed <= calls`, and zero nanoseconds if `timed == 0`. Missing, malformed, overflowing or backwards clock samples count the outcome without contributing time. An equal pair of stamps is a valid zero duration.
- Report coverage and divide group nanoseconds by its own timed count only when positive. A sum over incomplete coverage is a partial observation. A missing line, failed close or clock loss deserves explicit qualification.
- Interpret a clean, complete total only within its actual lifetime. A ratio to runtime elapsed needs confirmed matching boundaries. Any phase attribution needs additional matching snapshots.

## Reproduce the synthetic experiment

On Linux x86-64 use an existing local Skrillex repository, Python 3, Git, GNU patch, GCC, Clang with UBSan, the static AArch64 GNU toolchain and QEMU user mode. No renderer headers, Vulkan stack, display, guest, GPU device or VM are required.

```sh
python3 -IB run.py "$SKRILLEX" > repeat.json
cmp result.json repeat.json
```

The runner pins one CPU at nice 19 and archives only named Git objects. It uses a fresh temporary directory under this test and applies the patch with zero fuzz. The test links the actual native adapter and exercises original replay attach/close, device `end()` and reset. The fixture injects the result of a mutation directly into `end()`, without sending commands or touching any ring. Host EGL, renderer calls, native clock, diagnostic clock and sleep are isolated doubles. The doubles deliberately fail on unexpected renderer operations. The mock headers are for this test alone.

For each compiler the runner compares standalone production-style objects at -O2 without debug or sanitizer metadata before and after the disabled patch. Four executable variants cover pristine, patched-off, enabled, and enabled together with the existing submit and backing diagnostics. The latter exercises their device-side coexistence. The test compares event traces, errno, return codes, sequence rollover, quarantine, reset behavior and legacy output byte for byte. It checks every field and the position of the new line, and exercises overflow saturation. Clang executable runs include UBSan. AArch64 execution is via QEMU Cortex-A57.

## Recorded result

The three compiler configurations passed all four variants with identical legacy traces across 22 cases each. Pristine and patched-off standalone objects matched within each compiler. The enabled traces, including the diagnostic lines, agreed across all three targets and both enabled profiles.

| Synthetic outcome | Calls | Timed | Sum of valid intervals, ns |
|---|---:|---:|---:|
| Completed | 13 | 5 | 81,111 |
| Native timeout return | 3 | 1 | 5,000,002,000 |
| Other finish error | 5 | 4 | 120 |
| Pre-existing restore error | 1 | 0 | excluded |

These are deliberately scripted values, including malformed clock pairs. The 22 finish entries generated 42 extra clock reads with diagnostics and zero extra reads without them. The legacy closure recorded 14 fence callbacks, 22 waits and zero outer polls. One of the callbacks carried a mismatched ID. A separate failure before finish contributed to the ten backend failures. This is a fault-injection session with a failed close followed by a fresh clean zero-count session. It supplies no elapsed-time estimate for a real GPU.

## Future integration choices

The close-only variant keeps existing runtime sample rows untouched. A future admission process must explicitly recognize the extra close line, verify shutdown and qualify a separate instrumented binary. An interrupted run that never closes loses the aggregate. If phase measurements are needed, expose a serialized snapshot getter for the same host state and add one versioned row after the existing runtime statistics with matching final, retired and calls keys. Use adjacent differences only within a single attachment and reject malformed or overflowing intervals. Such periodic output requires separate reader, log-budget and observer-cost tests. Existing release profiles remain untouched.
