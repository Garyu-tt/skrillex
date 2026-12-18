# Standard VirtIO-net endpoint and host frame contract

`include/skrillex/virtio_net.h` and `source/virtio_net.c` implement a modern
VirtIO network device on the shared MMIO transport. The guest sees standard
device ID 1, queue 0 for receive and queue 1 for transmit. The implementation
does not depend on a host OS, guest OS, processor architecture or radio device.
It uses the native platform's existing network stack through a caller-supplied
Ethernet frame callback; this change adds that contract, not a radio driver.

The protocol reference is [VirtIO 1.2 section 5.1](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html).
The generic register, queue, IRQ and reset contracts are described in
[virtio-mmio-endpoints.md](virtio-mmio-endpoints.md).

## Guest interface

| Interface | Implemented behavior |
|---|---|
| Features | VERSION_1 is required; MAC and STATUS are offered but optional |
| Configuration | Six-byte MAC and little-endian 16-bit link status |
| Queues | RX at index 0, TX at index 1; direct split rings, up to 256 descriptors each |
| Packet header | Modern 12-byte VirtIO header, including `num_buffers` |
| Ethernet frame | 14 through 1514 bytes, excluding FCS and VirtIO header |
| RX buffers | One descriptor chain per frame; scatter buffers are supported |
| Offloads | No checksum, segmentation, mergeable-buffer or control-queue features |
| Interrupts | Shared level-triggered used-buffer and configuration status |

Frames are bounded to the initial 1500-byte MTU. Larger frames and VLAN frames
above 1514 bytes require a later negotiated extension. No feature advertises
offloads or jumbo frames. Unknown TX flag bits are ignored as required by the
protocol; checksum requests or a nonzero GSO type fail before a backend call.
Unused header fields cannot control the copy length.

For RX, the device writes a zeroed modern header with `num_buffers=1` followed
by the complete frame. It reports only the initialized writable prefix. Extra
guest capacity remains unchanged. A receive chain too small for the whole frame
is consumed with zero used length and the incoming frame is dropped, without
truncation or writes beyond supplied buffers. Invalid directions, overlapping
writable payloads, ring aliases and inaccessible memory fail before mutation.

## Host backend and ownership

The caller initializes a `SkrVirtioNet` with `skr_virtio_net_init()`, a nonzero
unicast MAC, a link state, and a `SkrVirtioNetIo.send` callback. Mapping uses
`skr_virtio_net_map()` and a caller-owned `SkrVirtioMmio`. Keep the device,
transport, context and callback alive until the mapping ends. Endpoint state
must be disjoint from guest memory.

The send callback receives an Ethernet frame without the VirtIO header or FCS.
It borrows the frame only until return:

- `SEND_ACCEPTED` commits the whole frame once. The TX chain is completed with
  zero used bytes; later polls cannot transmit it again.
- `SEND_RETRY` commits nothing. Device counters, guest buffers and the used ring
  remain unchanged, so the caller may retry after backend capacity is available.
- `SEND_ERROR` commits nothing and causes NEEDS_RESET plus a configuration IRQ.

A synchronous backend response may call `skr_virtio_net_enqueue_rx()` during
an accepted send. It must not reenter queue service or retain the borrowed TX
pointer. A backend that has already accepted an operation must never report
RETRY or ERROR for it.

`skr_virtio_net_enqueue_rx()` copies a frame into an eight-entry bounded FIFO.
It does not access guest RAM. If full, it leaves the incoming frame with the
caller for retry or drop and preserves existing packets. The same applies to
invalid frames or a down link, with distinct result codes. The caller pumps
native backend events and then calls `skr_virtio_mmio_poll()` on the serialized
CPU execution path, including while the CPU waits for I/O. No internal threads,
sockets, allocators or locks are introduced.

`skr_virtio_net_set_link()` reports whether the state changed. On change, the
caller invokes `skr_virtio_mmio_config_changed()` to update the generation and
notify a running guest. TX while down consumes and counts a dropped frame.
Reset clears pending RX frames while retaining MAC, backend, current link and
lifetime counters; the transport resets rings, status, generation and IRQ.

## Validation and remaining integration

`make build/virtio-net && build/virtio-net` drives actual MMIO register accesses,
split-ring descriptors and guest RAM above 4 GiB. It covers optional feature
decline, modern header encoding, segmented TX headers, retry without advancing
the used ring, once-only delivery, bounded RX pending state with no premature
RAM writes, scatter copies and untouched guard bytes, queue wrap, short-buffer
drop, malformed chains, unsupported offloads, backend errors, physical and
host-backing aliases, IRQ suppression/acknowledgement, link generation and reset.
It also verifies that a synchronous backend reply is queued during TX and
delivered only by a later serialized RX service.

The suite passes normal host execution and AddressSanitizer plus
UndefinedBehaviorSanitizer. Leak checks are explicitly disabled because the
executor's ptrace environment does not support LeakSanitizer. Exact commands,
source hashes and unmodified output are in
`docs/evidence/p1-virtio-net-20261218/validation.json`.

This commit has no host network adapter or runner wiring yet. These contract
tests do not establish guest driver discovery, DHCP, DNS, HTTPS, package
downloads or physical network operation. The next integration gate must connect
an existing native backend and exercise an unchanged distribution driver.
