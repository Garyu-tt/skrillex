# Restoring three configured, drained split queues after GET_DISPLAY_INFO

A synthetic x86-64 guest completed two disk reads and one display query, serviced IRQ9, read back 1280 × 720, and executed CLI. At this **single** cut (121 retired instructions) all three queues were configured and drained. A fresh process restored the CPU, RAM, PIC, disk and mock GPU. The guest then issued GET_CAPSET_INFO, serviced another IRQ9 and halted at instruction 146. No previous disk request or graphics command ran again.

## Why a separate test format is needed

The published VGPUNEG1 contract ends at 27 negotiation accesses, zero requests and empty queue layouts. Its observer marks later MMIO ineligible. SKRBMM01 accepts only the IRQ5 PIC mask. Here IRQ2 and IRQ9 are also unmasked, ELCR is 0x0200 and three interrupts were accepted. Both prior policies reject this state. The original checks remain intact.

The new driver compiles the previous fixtures in a private directory. It adds a separate admission predicate using the same profile, ownership and backend checks, with exact expectations for the later transcript, PIC, command count and drained queues. The only permitted image is 2,234,916 bytes, SHA-256 `f7bb7eb877feee4c66386ce25ef526d4e0e75a7d6674fd4997109516b78725c8`. The external seal and fixed epoch bind the complete generation.

| Bytes | Content |
| ---: | --- |
| 2,098,388 | Previous CPU and legacy-device codec including the shared PIC and 2 MiB low RAM |
| 4,096 + 440 | Disk DMA page and MMIO transport summary |
| 131,072 + 440 | GPU DMA and MMIO transport summary |
| 480 | Test extension with tag and epoch (16), medium digest (32), GPU statistics (48), poll count (8), logical IRQ transitions (5) and 53 seven-byte MMIO records (371) |

The extra 480 bytes are a test design choice. They extend the earlier one-way observation. Neither the old observation nor arbitrary checkpoints are importable.

## Import contract and control

1. Check size and compiled-in digest before decoding. Start fresh device instances with fixed mappings and a synthetic read-only medium. Initialize each transport over **blank** DMA because ordinary QueueReady calls split_init and clears the used header. For the GPU this involves negotiation and 19 setup writes from compiled constants.
2. For each device, copy its saved DMA bytes after initialization. Rebind the three direct rings with the public skr_virtio_split_rebind_idle helper. Require completion indices 2, 1 and 0, respectively. Compare each staged transport to its sealed layout, selectors, state and cursors. Check that polling does no work and IRQ connections preserve every CPU PIC field.
3. The first unfenced display query changed the public command counter, response and ring, with no resources, contexts, private backing, fence or backend submission. Restore that counter from the seal. Carry four prior MMIO audit records forward separately from the fresh MMIO operations. Never replay a doorbell during import.
4. Require the exact full record again before any guest instruction. The continuation performs one fresh notification. It consumes ring entry one, reads mock capset ID 2, version 2, size 16 and finishes at a total of two GPU commands, four PIC acceptances and zero backend submissions.

The CPU path uses the public split-queue API and numeric public state. The pinned evidence fixtures also inspect private implementation details for test assertions, including that the GPU resource and context tables are empty. No production import API was added. The profile excludes diagnostic extensions with additional private lifetime counters.

## Comparisons

A separate replay_execute run checks every unsplit stop. A fresh process repeats each observation from the single cut. Round-trip bytes at 121 match exactly. At 126, 127, 131, 132, 134, 135, 136 and 146 the only difference is byte 56, charging a second host call. These cover publication, notification, status capture, ACK, each PIC EOI, IRETQ and final HLT.

**The transport summaries and audit history at 121 and 126 are identical.** The new available index is visible in GPU RAM before the second notification. At 126 the public rebind helper returns RETRY and keeps the destination unbound. The test rejects 34 distinct malformed or mismatched records and 17 individual invalid state changes. Post-cut observations cannot be used for import.

## Reproduce

Use the LF Skrillex tree containing the published p1-cpu-virtio-gpu-restore-20261221 and p1-cpu-virtio-gpu-irq9-20261221 packages and their pinned dependencies. From this directory on Linux AMD64 with GCC, GNU ld and Python 3, set SKR to that tree and select a permitted CPU. Compilation and execution are sequential. Images stay in pipes and memory.

~~~sh
sha256sum -c SHA256SUMS
nice -n 19 taskset -c 2 python3 -B run.py --root "$SKR" | cmp - results.txt
nice -n 19 taskset -c 2 python3 -B run.py --root "$SKR" --ubsan | cmp - results.txt
~~~

Both modes produced SHA-256 `6f4a6f473cc724147d8ae19ae115c28a4e54bb310ccd6ae46af1ac6ca56acfbc` for results.txt. This is a synchronous USIR and mock-backend experiment. It does not cover outstanding work, arbitrary commands, active VirGL state, host clocks, stock Ubuntu or a running physical session.
