# REP STOS performance investigation

## Baseline (2026-12-18)

Isolated from CPU freeze `202587a4f64d4877f4130fce7e9eeb57e80f3e6d`.
No production changes, CPU-profile changes, device operations, or active-probe changes.

`make build/x64-rep-benchmark && build/x64-rep-benchmark` measures the hosted
reference runner using ordinary AMD64 REP STOS/MOVS bytes and explicit scalar
load/store/add/sub/branch loops. Each sample writes 128 KiB by repeatedly operating
on the same mapped 4 KiB page. Three samples report median/min/max. Full memory,
RCX/RSI/RDI and final RIP checks precede reporting. The independent AMD64 REP
instructions also check the expected final byte arrays. Native cache-resident
throughput is not a DRAM bandwidth measurement or an emulation-speed target.

Baseline medians: STOSB 3.38 MiB/s, STOSQ 29.25 MiB/s, MOVSB 3.04 MiB/s,
MOVSQ 22.17 MiB/s. Explicit scalar loops: 1.31, 11.41, 0.88, 6.68 MiB/s.
Exact samples and host/compiler metadata are in `evidence/`. These are microbenchmarks,
not evidence that REP dominates real boot time. No local AArch64 compiler or QEMU
was available; no target or laptop was used for this task.

The original runner retires a REP instruction only when its final element finishes;
unfinished elements leave RIP unchanged and retire zero instructions. After 1,024
unfinished elements in a run call it yields with restart state. Interrupt routing
and polling currently occur before every element. Any proposed batching must retain
the yield boundary, exception/partial-write order, DF and overlap behavior, and
handle executable/page-table aliases conservatively.

## Conservative STOS page window

`execute_stos_page` now handles REP STOSB/W/D/Q only when IF=0 and there is no
interrupt router or progress observer. Opaque interrupt-source peek callbacks
were not called in the original IF=0 path and remain uncalled. The machine API's
existing serialization requirement excludes concurrent RAM/mapping mutation.
No pointer/window survives an outer runner iteration. IF=1, callbacks, and all
MOVS/CMPS/SCAS operations retain the element path.

A window is at most one 4 KiB base page, one contiguous writable RAM region,
the remaining RCX elements, and the remaining unfinished-element quantum.
Both DF directions and unaligned elements are supported when the complete span
fits. It falls back for page/region splits, MMIO, noncanonical spans, or pending
A/D updates. The original element path therefore publishes the first A/D update.

Before writing, it rejects any host-RAM overlap with the actual executing
instruction or any full eight-byte entry in the code and destination page walks.
`skr_x64_mmu_tables_disjoint` derives these dependencies from the complete internal
walk, including intermediate entries and already-accessed/dirty entries. Physical
aliases using different machine regions but the same host backing are caught.
Instruction fetches that cross a base-page boundary also use the original path.
These checks prevent STOS itself from changing its next decode or translation
inside a batch. Failed speculative checks publish no data or A/D updates.

After the fill, RDI/RCX advance by exactly the completed elements, flags remain
unchanged, and cache invalidation still precedes future instruction execution.
Only the final element retires the REP instruction. Unfinished-element accounting
includes intermediate elements of a completed batch and remains shared across
multiple REP instructions in the same run call. It still yields at 1,024.

## Measured result and limits

The calibrated benchmark doubles the round count until the first sample lasts
at least 25 ms, then reports three samples. Identical fixtures run against a
separate worktree of unchanged `202587a` and this implementation:

| Hosted reference, repeated 4 KiB | Original MiB/s | Page window MiB/s |
| --- | ---: | ---: |
| REP STOSB, IF=0 | 2.32 | 1,828.88 |
| REP STOSQ, IF=0 | 29.92 | 6,307.23 |

These observed ratios are about 788x and 211x for this eligible microbenchmark.
They measure removal of fetch/decode/page-walk work, with cache-resident buffers.
The shared host shows timing variation in unchanged MOVS/scalar controls; exact
ratios are not guaranteed. Neither Switch performance nor whole-boot attribution
has been measured by this lane. IF=1 and callback-heavy work receives no such
speedup. The active replay's router/observer were independently confirmed NULL,
but real STOS frequency and IF state still need profiling. MOVS remains unchanged.

## Verification

`x64-stos-page` compares real AMD64 STOS results for widths 1/2/4/8 and both DF
directions, unaligned/cross-page addresses, zero/short/quantum-sized counts and
resume state. Additional controls cover a shared quantum across two REP operations,
page faults after partial progress, split-element rollback, MMIO/write protection,
undefined DF, zero instruction-budget rejection, and noncanonical addresses.

Coherence controls overwrite executing code through a distinct physical alias,
clear every paging level with A/D already set, set the code leaf's NX high byte,
mutate code from an interrupt router between elements, preserve observer callbacks,
and test an already pending interrupt with IF enabled/disabled.

The final fixture has 286 guest checkpoints and 204 native cases. Original and
optimized sources produce the same architectural digest `26da12a66b80d914`.
The UBSan run has the same digest and passes. The full existing system
stack/string regression also passes. Original full
logs, including two corrected fixture expectations (USIR DF index and zero-budget
API rejection), are kept in `/workspace/scratch/bbd0941aa1fa/rep-stos-logs/`.

Independent production review by `sse_baseline` found no blocker. No hardware
access, active probe modification, external publication or CPU-feature change
was performed. Root owns integration and any future target measurement.
