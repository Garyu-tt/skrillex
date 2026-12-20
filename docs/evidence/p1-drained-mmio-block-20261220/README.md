# Drained VirtIO Block MMIO checkpoint on synthetic media

This experiment restores the complete modeled MMIO transport for **one
negotiated, healthy, read-only block queue** at a stopped boundary. It
extends the [split-ring test](../p1-virtio-rebind-20261220/README.md)
through guest MMIO transactions and a fresh PIC8259. It uses no host
disk image, external endpoint, rendering service or guest operating system.

## Reproduce

From this directory on Linux AMD64 with GCC, taskset, ASan and UBSan, run
the following with a single available CPU. The repository argument defaults
to the containing checkout. The script checks [source.sha256](source.sha256),
builds one temporary executable at a time and requires identical output in
both builds. A separate [recorded run](results.txt) used GCC 15.2 on CPU 0.

~~~sh
nice -n 19 taskset -c 0 sh run.sh /path/to/skrillex
~~~

Both the optimized and ASan plus UBSan builds produced stdout SHA-256
7fc38f239fe7a152bc23ed1b9df9e2c3ec960dd85b7666071004d9abe7f143fd.

## Boundary and record

The test borrows the earlier MMIO negotiation, synthetic two-sector medium,
per-sector counters and three-descriptor requests. It includes the current
transport implementation directly to check private endpoint and mapping
callbacks. The staging helper is experimental code in that same translation
unit. Production code and the public ABI are unchanged.

The caller supplies stopped execution, an independently retained epoch,
medium digest, polling policy and SHA-256 of the entire record. The test
stops between synchronous operations and constructs those inputs locally.
There is no concurrency protocol here. RAM is transferred separately. The
new machine has its own 4096 bytes of read/write RAM at 0x100004000, an
independent immutable 1024-byte synthetic medium, a new block object and
a freshly mapped, disconnected transport at 0xf0000000. Only the single
queue can be active. All seven unused transport slots must be empty.

The 244-byte record uses explicit little-endian numeric fields. SHA-256
digests use conventional digest byte order. No native object representation,
callback, file descriptor, pointer or host read counter crosses the boundary.

| Byte range | Contents |
| --- | --- |
| 0 15 | SKRBMM01 tag and 64-bit checkpoint epoch |
| 16 55 | MMIO and RAM bases, lengths, IRQ5, sector size and capacity in sectors |
| 56 87 | Device ID, queue count, config length, endpoint offered and required features, negotiated features |
| 88 111 | Device, driver and queue selectors, status, interrupt bits and config generation |
| 112 143 | Ready, size, completed cursor and all three 64-bit ring addresses |
| 144 175 | Both PIC chips, line levels, ELCR and accepted interrupt count |
| 176 243 | Polling policy, RAM digest and immutable medium digest |

The endpoint requires RO. The transport adds VERSION_1. The accepted
driver feature set is exactly their union. Status must equal 15, with one
ready, valid, drained direct split ring. All three selectors retain all
32 bits. The implementation accepts out-of-range selector writes, and
reads of absent feature or queue pages give zero. SHM_SEL has no stored
state in this implementation. The original source test and the restored
branch use the same fixed eight-entry layout above 4 GiB.

The import validates the destination owners and entire record, stages the
queue through skr_virtio_split_rebind_idle, checks both ring headers and
validates interrupt consistency. Only then does it publish the staged
transport and PIC and connect the new callback. The callback immediately
drives the already validated level. A failed operation leaves the entire
destination byte-for-byte unchanged. No ordinary fresh queue initialization
runs during the import.

## Results

The eight comparisons cover interrupt masks 0, 1, 2 and 3, generation 257,
pending and in-service interrupts with high and low lines, both IRQ5 trigger
modes, both suppression flags, and cuts after 1, 65,535 and 65,536 reads.
The standalone PIC uses reset vectors, fixed priorities, and only IRQ5
unmasked. The guest observes vector 0x0d. The tests compare the drive trace
after the initial callback, register reads, accepted counts, the serialized
state, complete RAM and all immutable media bytes against the continuous
branch. A partial acknowledgement of mask 3 retains the asserted line.

Empty polls, an empty QueueNotify and re-enabling the identical layout
produce zero repeated reads. The next sector-one IN produces exactly one
read and 513 used bytes. A sector-zero OUT returns IOERR and one used byte.
Both branches then reset through MMIO. The restored branch's backend
counters are exactly 0 and 1 before reset.

* 579 import rejections include 244 single-byte mutations, 245 wrong lengths,
  60 structure or identity cases, 21 destination cases, six ring cases,
  one repeat import and two stale-generation cases. Structural test inputs
  have independently recomputed fixture digests so the parser itself is
  exercised. Eight export failures preserve the previous output record.
* The pending-request control rejects the cut, then services the pending
  request exactly once on the original binding.
* Two cuts separated by 65,536 completions have cursor 8 and all 4096
  RAM bytes identical. Their records differ only by epoch. Independent
  generation evidence is essential even with fully matching ring bytes.
* Replaying ordinary QueueReady loses the pending interrupts and generation,
  and reissues the old IN even when all RAM bytes look correct afterwards.

## Integration limits

In tools/linux/replay_disk.c, attach_opened connects IRQ immediately after
mapping. A fresh transport drives low. Connecting it to a restored PIC too
soon clears a pending level interrupt. For an accepted high edge, lowering
and raising the line creates an extra request after EOI. Both failure
controls reproduce this behavior. Production work needs an explicitly
deferred connection and a validated whole-machine PIC shared by all sources.
The standalone PIC profile here cannot substitute for Linux PIC state.

The simulated suppression of QueueNotify is accepted only with an explicit
caller polling policy. The inspected host_service in tools/linux/replay.c
polls GPU, input and networking where enabled, with no corresponding block
poll. Retain the refusal for suppressed notification unless progress is
otherwise guaranteed. The normal notify path remains covered separately.

The comparison uses a synthetic read callback. It does not import a Zstd
decoder, persistent read accounting, caches, writable media, COW metadata,
CPU state, active graphics, a device in mid-transfer or an arbitrary map.
The independently retained seals and quiescence are caller obligations.
The next integration test should stage a shared PIC with another pending
interrupt, validate the entire stopped machine and bind all IRQ sources
without transient line changes before resuming the guest.
