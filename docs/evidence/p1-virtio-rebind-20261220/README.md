# Read-only VirtIO Block progress across an idle split-ring rebind

Run `sh run.sh /path/to/skrillex` on Linux AMD64 with a compiler supporting AddressSanitizer and UndefinedBehaviorSanitizer. By default the script uses the containing repository. It builds in a temporary directory, prints the source hashes, and runs an optimized build followed by ASan plus UBSan. Both passed on the source bytes recorded in results.txt. No actual block device, production RAM, storage image or external endpoint is used.

## Integration result

The uninterrupted branch negotiates VERSION_1 and RO through the modeled VirtIO-MMIO block transport, programs an eight-entry queue above 4 GiB, and submits reads of synthetic sector zero. Each request uses a real direct chain with separate header, sector and status descriptors. The callback counts reads for each sector. The original guest acknowledges outstanding used-buffer interrupts. The stopped branch has a separate machine, a second 4 KiB RAM mapping at the same guest address, and a fresh block object with independent synthetic media and callback owner. Only RAM, queue layout and the completed cursor are transferred. The restored branch calls `skr_virtio_split_rebind_idle` and services the lower-layer queue directly with `skr_virtio_block_request`.

| Prior completions | Saved cursor | After next IN | After rejected OUT |
|---|---|---|---|
| 1, each avail flag | 1 | 2 | 3 |
| 65,535 | 65,535 | 0 | 1 |
| 65,536 | 0 | 1 | 2 |

The first poll after rebinding observes EMPTY, with zero callbacks and no interrupt. The new sector-one IN results in exactly one read, a 513-byte completion and status zero. The OUT to read-only media produces status IOERR and a one-byte completion. Both original media copies remain unchanged. After each request, all 4,096 RAM bytes agree with the continuous MMIO control. Both interrupt choices and preservation of both suppression flags are checked.

The six failure controls cover a stale cursor, reserved used and available flags, a pending request, excess pending count and a write-only used ring. Each rejection preserves guest RAM and the destination queue. The valid pending request is then serviced exactly once through the unaffected queue.

## Why this remains a component result

A second control preserves one completed IN with used and configuration interrupts pending and generation 1. When a new MMIO transport is mapped and the ordinary setup sequence replayed, QueueReady calls `skr_virtio_split_init`. The used index becomes zero, while avail.idx stays one. The new transport also has zero interrupt bits and zero configuration generation. Its first poll reads the old sector again. All 4,096 RAM bytes then match the original, so a RAM-only equality test would miss the duplicate. The independent backend counters expose it.

Transport import should validate a single trusted generation for RAM, immutable media identity and capacity, device and driver features, selectors, queue configuration and cursors, status, interrupt bits and configuration generation. Validate all ready queues and mutual disjointness before publishing any restored transport. Rebind the endpoint, callbacks, interrupt line and guest memory using fresh owners. Preserve pending interrupts even on drained queues. An idle ring with a wrapped 16-bit index cannot establish provenance. Keep callbacks quiescent and preserve the polling policy when notifications are suppressed.

This covers a read-only synchronous block component at drained boundaries. A complete MMIO restore, writable overlays, asynchronous device state, CPU and active graphics remain outside the test.
