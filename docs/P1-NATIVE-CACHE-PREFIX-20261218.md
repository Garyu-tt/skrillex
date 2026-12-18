# Native cache: revalidate a complete instruction prefix

## Implementation

The fixed native runner fetched and compared up to 960 executable bytes before
every cache hit. Many guest loads and stores form one-instruction blocks, so a
two-byte instruction repeatedly copied its speculative decode window, sometimes
walking an unrelated next page as well.

Paged fixed-cache execution now first checks whether the existing entry ends at
a complete branch, return, memory instruction, or the same instruction limit.
It fetches those consumed bytes through the current execute-permission-checked
page tables and compares them exactly. A match can reuse the existing native
block. A changed or incomplete prefix falls back to the original full fetch and
decode path. `MEMORY_BOUNDARY`, `UNSUPPORTED` and `INPUT_END` retain that full
path because their stopping decision depends on following bytes or the input
span. The instruction count and budget key continue to include the one-step
interrupt shadow restriction.

This is a shorter fresh code check. It stores no guest TLB or host-pointer
shortcut. Before any guest data or native effects, the existing accessed-bit
staging still checks the consumed bytes. If applying A changes an executable
page-table alias, a fresh fetch observes that change and restarts decoding.
Native arena ownership, PE synchronization and per-instruction data/MMIO
validation keep their existing contracts.

## Measured component result

Generated AArch64 code ran under `qemu-aarch64 -cpu cortex-a57` on the existing
WSL build host. This is not a Switch measurement. The baseline is the frozen
`a578f58150ab0d2fff54311e8d6b8ac68328def0` tree, recovered locally as
`438e188c5f18d78c90974e969407e9027626b973`. Both builds use the same compiler
arguments, native arena, guest loop and test wrapper.

The guest performs 50,000 iterations of load, increment, store, decrement and
conditional branch near a page boundary. Every run verifies the final stored
value and registers. Both versions retire 250,000 instructions, execute
200,000 native blocks and report 199,995 cache hits. Five baseline/candidate
pairs alternate their execution order; each process starts with a cold cache.

| Observation per run | Baseline | Prefix revalidation | Change |
| --- | ---: | ---: | ---: |
| Requested executable bytes | 192,000,960 | 48,404,788 | 74.79% fewer |
| Requested executable spans | 400,002 | 250,006 | 37.50% fewer |
| Median elapsed time, five samples | 0.842297101 s | 0.545095484 s | 35.28% less |

The counter wraps the real `skr_machine_ram_span` call only for executable
reads. These are requested bytes, including ordinary cold/fallback fetches;
they do not measure memory-bus traffic. The clock covers the actual runner
call, including initial translation and native execution. The measured median
ratio is 1.545 in this component. Whole-boot speed, Switch speed, KDE and
hardware graphics acceleration remain separate acceptance measurements.

## Qualification and independent review

The original source fails the new two-byte-hit observation, while the candidate
passes it using actual AArch64 emission and execution. This negative control
demonstrates the previous fetch cost; it does not claim that the old source was
architecturally incorrect.

Both direct and two-way fixed-cache regression suites pass. Existing controls
cover executable write aliases, PTE replacement and NX, page-table aliases,
cross-page transactions, lease contention, arena bounds and PE synchronization.
The new fixture compares native and reference registers, flags, retirement,
faults and RAM/page-table contents after each operation. It additionally checks
changed unused tails, consumed instruction mutation, A-bit restoration,
consumed versus speculative page faults, all three excluded endings and
reduced budgets/interrupt shadows.

An independent review identified a missing warm executable PTE-alias case.
The added case first caches `ADD EAX,imm32`, then maps the same PC onto a leaf
page-table alias whose initially identical bytes change to `AND EAX,imm32`
when A is committed. It requires exactly one AND, no stale ADD hit, and a later
hit on the AND block. The test runs in both cache geometries. Its sensitivity
control bypasses the post-A prefix refetch only in a separate temporary source
copy and fails native/reference flags parity, as required.

Raw commands, source hashes, stdout/stderr, timing samples and the separate
review follow-up are retained in
[the qualification record](evidence/p1-native-cache-prefix-20261218/qualification.json).
The production hashes are identical between the measured build and the
review follow-up; only the additional regression changes its test-source hash.
The [independent review](evidence/p1-native-cache-prefix-20261218/REVIEW.md)
records the semantic checks and their limits. The final source also passes the
[local paged and borrowed-mode checks](evidence/p1-native-cache-prefix-20261218/local-validation.json).

## Reproduce and rollback

```sh
sh tests/check_x64_native_fixed_cache.sh
FIXED_CACHE_ASSOC=1 sh tests/check_x64_native_fixed_cache.sh
```

The fixture's optional `--benchmark` mode prints one JSON record; `--warm-alias`
runs only the independent alias case. The exact standalone fixture compiler
argv is preserved in the qualification record. It uses the same fixed-cache
configuration as the script and additionally links
`-Wl,--wrap=skr_machine_ram_span`. For a baseline comparison, compile that same
fixture against the pinned baseline source, run only `--benchmark`, and retain
the unchanged guest-state assertions. The default fixture requires the new
short-fetch behavior and therefore deliberately fails on the old source.

Reverting this isolated change restores the prior full-window check. Guest
images, the accepted S27 configuration and physical boot slots are not inputs
to this component qualification.
