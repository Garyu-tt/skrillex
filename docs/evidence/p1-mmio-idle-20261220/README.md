# Idle MMIO restore witness for one synthetic read-only block device

The original and restored branches both use the real modeled VirtIO-MMIO transport after the cut. The first restored poll completed zero chains and issued zero reads. The next poll issued exactly one read of sector one. All 4,096 guest RAM bytes, status, queue cursor, configuration generation and interrupt behavior agreed with the uninterrupted control.

## Reproduction

Run `sh run.sh /path/to/skrillex` on Linux AMD64 with GCC, Git, ASan and UBSan. The default root is the containing repository. The script compares the ten dependency files to their Git blobs in `7c7e1004b79c6abe2ae4a5abfe8756a52ce04153`, builds in a temporary directory, and runs an optimized test and a sanitized test. [Recorded results](results.txt) include the fixture hash.

The C translation unit reuses the setup helpers from the published `docs/evidence/p1-virtio-rebind-20261220/rebind_block.c` fixture by renaming its entry point. It also includes the unchanged `source/virtio_mmio.c` so the test-only adapter can operate inside the transport implementation. Nothing is added to the production API. No actual storage, kernel, device, guest process, network or graphics stack is involved.

## Fixed cut and admission

The source has completed one IN on sector zero. The only configured direct split ring is drained with avail.idx, used.idx and completed all at one. Both the USED and CONFIG interrupts are pending. Feature selectors are one, and queue selector seven intentionally probes an absent queue. This is a legal selection with QueueReady reading zero. Selecting queue zero after the first poll shows the real queue still ready.

The 4,328-byte image consists of 25 explicit little-endian 64-bit scalars, the 32-byte synthetic medium digest and 4,096 guest bytes. Its verified SHA-256 is `5d189d4e6227beb371a5659e765dd17c8637dd1779ccf91bed59a1e93710cdc0`. It contains no host addresses, function pointers, descriptors or C object padding. The fixture pins the exact image independently and holds a separate single-use session ticket for that point. The session tag is deterministic for reproducibility. Ticket consumption is local to the test process and supplies no durable replay protection.

The private destination has a separate RAM mapping and fresh read-only medium, backend owner and IRQ sink. The adapter verifies its binding, checks the staged bytes and exact supported device state, then calls `skr_virtio_split_rebind_idle` into a temporary queue. A successful `skr_virtio_mmio_map` supplies new callbacks. The white-box adapter installs validated scalar state and the rebound queue under exclusive ownership before connecting the new IRQ sink. This avoids a guest QueueReady write that would clear the used header. All subsequent polling, notifications, register inspection, interrupt acknowledgment and configuration changes use the ordinary transport interfaces.

## IRQ and data checks

| Event | Interrupt bits | Line | Generation |
|---|---:|---:|---:|
| Initial connection after restore and first empty poll | 3 | 1 | 3 |
| ACK USED | 2 | 1 | 3 |
| ACK CONFIG | 0 | 0 | 3 |
| Poll next IN, empty notify, unrelated CONFIG ACK | 1 | 1 | 3 |
| ACK USED | 0 | 0 | 3 |
| Configuration change | 2 | 1 | 4 |
| ACK CONFIG | 0 | 0 | 4 |

The uninterrupted callback trace is `0101010`. The fresh sink receives `101010` starting at the saved high level. There is no artificial low pulse or duplicate callback. The fresh sector counters stay at 0,0 through the first poll and finish at 0,1. The second completion contains 512 bytes plus a successful status byte. Per-sector backend counters catch a duplicate read even if the resulting RAM happens to match.

The fixture verifies 35 refusals before attachment, including 25 scalar mutations. Separate deliberately inconsistent test tickets exercise deeper checks for pending work, a stale cursor and reserved flags. Each refusal leaves destination state, RAM, callback count and ticket consumption unchanged. Attempting to use the successfully consumed ticket again on a third fresh branch is also refused.

## Scope

This is a test of a known state transition on one synthetic device. It is intentionally limited to the exact negotiated RO and VERSION_1 feature set, capacity, selectors, generation, interrupts, queue layout and session point. It does not import arbitrary MMIO state. The public transport owns its fields and production callers still lack a supported restore operation. A production design must handle independent generation and media provenance, all ready queues and mutual disjointness, notification policy, IRQ routing and PIC state, and coordinated admission or rollback across all devices and CPU state. Writable media, in-flight operations, host time, GPU objects and physical presentation are outside this result.
