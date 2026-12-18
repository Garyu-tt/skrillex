# Fixed-cache observations: handoff and next measurement

## State at this checkpoint

The physical S31 audit found frequent new emission/full-sync paths, but its
original `native-blocks/cache-hits` counters could not identify why translations
were not reused. The [sealed audit packet](evidence/p1-s31-cache-audit-20261218/README.md)
contains the source analysis, 44 raw progress/statistics pairs, 2,538 sync-log
records and an independently reproducible calculation. The later operator point
is now confirmed by a separate raw-progress addendum; the original report was
not rewritten.

This branch adds **compile-time opt-in observations** for the fixed cache.
It does not change cache geometry, guest instructions, MMU policy, replacement,
the native presenter, or any running S31 artifact. No physical benchmark,
off-thread translation, KDE or guest graphics acceptance is claimed here.

Base: `30b827cc51754827f05d36b3be45ff78338350b1`. All production changes are in
the result/statistics headers, fixed-cache diagnostic helpers, runner counters
and existing statistics output. The public result extension exists only when
`SKR_DIAGNOSTIC_FIXED_CACHE` is defined.

## Enable and interpret

Build in a **fresh output directory**, defining `SKR_DIAGNOSTIC_FIXED_CACHE`
consistently for **every translation unit** that uses `SkrX64RunResult` or
`ReplayStatistics`. Mixing prebuilt objects with different definitions is an
ABI mismatch. For the existing native replay target, add the define to the
complete build's `CPPFLAGS`, retaining its normal include paths and flags.

The executable keeps the existing `--runtime-stats` option. With the compile
define and that option together, each existing statistics callback emits an
additional line starting with `fixed-cache-stats version=1`. Without the
option the diagnostic build remains silent. Without the compile define, the
result layout and output remain unchanged and no diagnostic counters execute.
Both local AMD64 and AArch64 GCC controls produced byte-identical baseline and
candidate objects for `x64_run.c`, `replay.c` and `replay_system.c` in this
default configuration. [Qualification](evidence/p1-fixed-cache-diagnostics-20261218/README.md)
records the exact commands and object hashes.

Each new line contains `final`, `retired`, `calls`, 25 counters and a separate
`overflow` flag. It introduces no guest bytes, operand/register values, seeds,
seed digests, code fingerprints, clock reads, MMU probes or per-block logging.
Counters belong to the serialized runner result; the replay adapter sums them
when its existing statistics observer is enabled.

| Counters | Unit and timing |
| --- | --- |
| `lookups`, `hit_prefix`, `hit_full`, `misses` | One native, non-system fixed-cache lookup outcome, after the initial executable view/system decode and before lift/A-bit/data/native validation. |
| `miss_empty`, `miss_pc`, `miss_span`, `miss_budget`, `miss_system`, `miss_bytes` | Primary reason that the **selected replacement slot** failed full matching. Priority is empty, PC, span, budget, system, bytes. No additional byte comparison is performed. |
| `prefix_skip_key`, `prefix_skip_tail` | Per-way prefix eligibility rejection: metadata incompatible, or compatible metadata with an ending that depends on following bytes/span. |
| `prefix_probes`, `prefix_matches`, `prefix_short`, `prefix_changed` | Per-way fresh prefix fetch attempts and their mutually exclusive outcomes. A second way can require another probe. Short/changed fetch falls back to the original full path. |
| `full_fetches`, `full_fetch_short` | Existing paged full-window fetch calls and calls returning fewer bytes than requested. A shortened speculative tail is not necessarily a guest fault. |
| `fetch_ad_commits`, `fetch_ad_retries` | Existing executable A-bit update batches, and retries when the required post-commit executable refetch is incomplete or changed. |
| `lift_attempts`, `lift_failures` | Actual calls to the lifter, and non-OK lifter returns. |
| `emit_attempts`, `emit_success`, `emit_failures` | Actual calls to the AArch64 emitter and their returns. Success means the emitter returned OK, **before native invocation or publication**. |

Prefix eligibility/fetch is checked **before system-op decoding**, so the
prefix counters also include interpreted/system instructions that never reach
a fixed-cache lookup. They do not partition `misses` or `native-blocks`.
Likewise a failed prefix can become a successful full-window hit. Do not label
all prefix fallback as lost translations.

The miss reason is deliberately limited to the selected slot. In 2way, a
changed version of the same PC can remain in one way while an empty second way
is selected. That event reports `miss_empty`, while `prefix_changed` still
records the earlier failed comparison. `miss_pc` means an occupied replacement
slot has another PC; without reuse history it does not prove a theoretical
conflict or capacity miss. `miss_bytes` can reflect a changed mapping/alias as
well as a write to code; it is not an exclusive self-modifying-code counter.

## Invariants and failure boundaries

While `overflow=0`, completed results and their aggregates satisfy:

```text
lookups = hit_prefix + hit_full + misses
misses = miss_empty + miss_pc + miss_span + miss_budget + miss_system + miss_bytes
prefix_probes = prefix_matches + prefix_short + prefix_changed
emit_attempts = emit_success + emit_failures
fetch_ad_retries <= fetch_ad_commits
lift_failures <= lift_attempts
full_fetch_short <= full_fetches
```

All fields use independently saturating `uint64_t`. Reaching exactly
`UINT64_MAX` is representable; a subsequent overflowing addition saturates and
sets a sticky flag. A result's overflow propagates to the aggregate. After
overflow, partition arithmetic is not meaningful. This flag is separate from
the old runtime-statistics `counter-overflow`, which still concerns its old
counter group.

A lookup hit is an observation of matching metadata/bytes, **not an executed
cache hit**. The warm executable-PTE-alias control first matches cached ADD,
then an A-bit update changes its executable view to AND. It records two
lookups, one prefix hit, one miss and one A-refetch retry, but the original
execution counter correctly reports zero reused executions and one native
AND block. A data fault can similarly follow a matching lookup without any
native invocation.

A successful emission can be followed by a host native-invocation failure.
The new counters retain `emit_success=1`; old native retirement stays zero.
The explicitly injected emitter failure instead records one attempt and one
failure, no success or native block. Those two boundaries are tested separately.

The unchanged fixed-cache safety checks still fetch current executable bytes,
honour page permissions, distinguish complete from tail-dependent block
endings, keep budget/interrupt-shadow restrictions and refetch after A-bit
commits before guest data/MMIO/native effects. Diagnostic helpers read only
already available cache metadata; they do not choose a slot or update its age.

## Qualification and reproduction

The [57-record evidence packet](evidence/p1-fixed-cache-diagnostics-20261218/qualification.json)
contains 22 command results from an isolated WSL/AArch64-QEMU test directory.
The driver finished with exit 0 in 99.5407504 seconds and verified its original
v3 donor checkout unchanged. No USB, COM, network configuration or physical
guest operation occurred.

Four builds cover direct/2way × observations off/on. Each runs the same 24
synthetic steps: 22 native/reference differential steps plus two explicitly
injected host failures. Within each geometry, off/on stdout and native-sync
stderr are byte-identical. Controls include cold slots, colliding PCs, changed
consumed bytes, unchanged consumed bytes with a changed tail, dependent-ending
full hits, reduced budgets, warm A-bit executable aliases, NX and data faults,
unsupported lifting, emitter failure and failure after successful emission.

The small numeric control checks aggregation, exact UINT64 boundary behavior
and sticky overflow. The actual CLI fixture retires 15,380 instructions in five
calls, produces four aligned statistics records, preserves guest serial output
and the ordinary default/progress log, and retains host-seed redaction. Its
intentional HLT exit code is 3. Broad existing cache/MMU suites were not rerun.

Use a new output directory; the script refuses to reuse one:

```sh
python3 -B tests/check_x64_fixed_cache_diagnostics.py \
  --output /tmp/fixed-cache-reasons-run-01 \
  --baseline /path/to/clean/baseline-checkout
```

The default compiler/emulator names are `aarch64-linux-gnu-gcc` and
`qemu-aarch64`; arguments or environment variables can select existing tools.
The optional baseline enables the three default-object byte comparisons.
The script preserves raw argv, exit codes, stdout/stderr, timing and source
hashes. It compiles only these small controls and one synthetic CLI fixture.

An independent source reviewer verified the six production seals, the default
object pairs, diagnostic units, metadata priority and ordering. The follow-up
review checked all 57 raw records, all 22 stream pairs and 10 source seals,
and read back the six AArch64 objects independently. See the
[review packet](evidence/p1-fixed-cache-diagnostics-20261218/README.md).

## Next work and rollback

The next measurement should use a bounded, fresh diagnostic sample after the
current physical run is finished, then compare the existing direct and 2way
variants with identical inputs and cold-cache conditions. No physical launch
is part of this branch. Existing observations justify a pilot around the
first 180 million retired instructions; root retains launch/admission control.

Geometry must be the only independent execution-policy variable: 2way uses
`SKR_X64_FIXED_CACHE_2WAY=1`, direct omits that define entirely. Both retain
128 slots and the 8 MiB code arena. Folded set mapping and possible second-way
prefix probes mean a higher reuse fraction need not give a proportional
speedup. Compare matched guest phases and actual emitter work. Diagnostic
counter overhead is itself opt-in; any final hardware timing claim needs an
uninstrumented comparison once the candidate is selected.

Off-thread translation remains a separate design problem. This patch adds no
workers and no parallel guest commit. A future worker would require immutable
translation inputs, private output, stale-result rejection, owner-side MMU/A-bit
revalidation and code publication, plus an explicit memory/stack budget.

Rollback is to rebuild without `SKR_DIAGNOSTIC_FIXED_CACHE`, or revert this
isolated change. The original source inputs, S31 runtime and working physical
slots are unchanged.
