# Portable VirtIO input and optional Linux evdev adapter

`source/virtio_input.c` implements standard VirtIO input device ID 18 on the
shared modern MMIO transport. The portable core contains no Linux file
descriptor, host path, physical Switch driver, allocation or background thread.
Another host backend can supply the same immutable capability snapshot and
complete event reports.

The protocol follows [VirtIO 1.2, section 5.8](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html).
Queue 0 is `eventq`; queue 1 is `statusq`. Configuration is the standard
136-byte selector/size/data structure. Name, serial, device IDs, properties,
event bitmaps and absolute-axis information use explicit little-endian wire
encoding. Only `select` and `subsel` are writable; unsupported selectors return
size zero. No device-specific feature is advertised. The shared transport
supplies `VIRTIO_F_VERSION_1`, direct split rings and interrupt status.

## Host integration

1. Initialize a `SkrVirtioInput` with `skr_virtio_input_init`, or initialize it
   through the Linux adapter below. Keep its discovery information immutable.
2. Map it with `skr_virtio_input_map` at the platform's assigned MMIO address.
   Expose that standard resource and its interrupt to the guest through the
   existing platform description. This module does not allocate addresses or
   modify a guest kernel.
3. Enqueue complete updates ending in `EV_SYN/SYN_REPORT` with
   `skr_virtio_input_enqueue_report`. Service the shared transport and route its
   interrupt through the existing machine interrupt controller.
4. Serialize backend enqueue/pump, MMIO access, queue service and teardown on
   one event loop. Device state and borrowed descriptors must outlive service.

One update can contain 256 events; the pending FIFO holds 1024 events. Full or
invalid enqueue operations change nothing. A receive buffer holds one complete
eight-byte event, including when its descriptor chain is scattered. A paused
guest can replenish buffers without losing the remainder of an update.
Malformed buffers fail before any payload, FIFO or used-ring mutation.
The optional status callback handles a complete guest feedback event; retry and
error results must have no external side effects. Without a callback, feedback
is consumed and ignored. The Linux adapter advertises no feedback capabilities.

## Linux backend using libevdev

`tools/linux/evdev_input.c` is optional host code. The embedding program chooses
and opens the native input node, then supplies a readable nonblocking descriptor
to `skr_evdev_input_init`. The adapter owns only its libevdev context. It neither
opens devices, grabs input exclusively, closes the supplied descriptor, writes
feedback nor changes a kernel driver. Use a separate endpoint for each native
device whose capabilities should remain distinct.

The adapter snapshots names, IDs, properties, event bits and absolute ranges.
It exposes `SYN`, `KEY`, `REL`, `ABS`, `MSC` and `SW`; native key-repeat values
are forwarded without advertising guest-controlled autorepeat. No LED, sound
or force-feedback backend is claimed.

Call `skr_evdev_input_pump` with an event budget from 1 through 4096. It stages a
whole report before enqueueing and stops native reads when the portable FIFO
cannot accept that report. A `SYN_DROPPED` discards the incomplete report,
consumes libevdev's synchronization delta, then sends a complete current-state
snapshot. Previously active multitouch slots are released in a separate frame
before reseeding them. This also repairs a key release consumed into an
incomplete report before the loss: such a release may be absent from libevdev's
delta. A guest reset increments `reset_generation`; the next pump forces the
same full-state recovery. See libevdev's
[event API](https://www.freedesktop.org/software/libevdev/doc/latest/group__events.html)
and [synchronization guidance](https://www.freedesktop.org/software/libevdev/doc/latest/syn_dropped.html).

Protocol-A or fake multitouch and snapshots exceeding a 256-event state report
are rejected explicitly. Persistent native I/O errors or oversized live reports
stop pumping with a negative errno; the caller must report and handle that
device failure. Teardown frees libevdev, leaving the borrowed descriptor open.

## Validation and remaining integration

Portable protocol tests are included in both host and AArch64 test lists:

```sh
make build/virtio-input build/virtio-mmio-endpoint build/virtio-mmio
build/virtio-input
build/virtio-mmio-endpoint
build/virtio-mmio
make build/aarch64/virtio-input
qemu-aarch64 -cpu cortex-a57 build/aarch64/virtio-input
```

The optional adapter test needs libevdev development headers and library. It is
not part of the default dependency set:

```sh
make build/evdev-input
build/evdev-input
```

`LIBEVDEV_CFLAGS` and `LIBEVDEV_LIBS` can select an existing private installation.
The adapter test uses real libevdev capability and state APIs; only descriptor
initialization and native event delivery are wrapped. It opens no physical
input node or uinput device. Tests cover selector lengths, byte order, scattered
events, descriptor faults, alias rejection, retries, FIFO wrap, reset,
backpressure, lost releases, multitouch recovery and borrowed-descriptor
ownership. These are protocol and backend tests, not evidence that a guest
input driver or desktop has consumed physical input. That subsequent gate must
use the unchanged standard guest VirtIO input driver and actual host events.
