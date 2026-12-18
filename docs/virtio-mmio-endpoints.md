# Generic modern VirtIO-MMIO endpoints

`include/skrillex/virtio_mmio.h` now separates the common transport from its
device-specific request and configuration callbacks. The original block mapping
function and block negotiation/reset behavior are preserved. A new endpoint can
use the same register, split-ring, interrupt and reset implementation without
depending on a host OS, guest OS, CPU architecture or physical platform.

The protocol reference is [VirtIO 1.2, sections 2.7 and 4.2](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html).
The existing modern split-ring implementation remains the queue engine. This
change implements transport reuse; it does not implement a GPU protocol or
establish a distribution boot or physical device result.

## Mapping and ownership

Call `skr_virtio_mmio_map_device()` with a zero-initialized transport and a
`SkrVirtioMmioEndpoint` value. The transport copies the endpoint description.
The caller keeps its context, callback code, machine and transport alive for
the entire mapping. Endpoint context and mapped guest memory must be disjoint.
The transport's public state fields remain implementation-owned.

| Endpoint field | Contract |
|---|---|
| `device_id` | Nonzero standard device identifier |
| `queue_count` | 1 through 8 direct split queues, each at most 256 descriptors |
| `offered_features` | Immutable device features; transport supplies VERSION_1 |
| `required_features` | Required subset of offered features; VERSION_1 always required |
| `config_bytes` | 0 through 256 bytes of device configuration |
| `read_config` | Reads aligned 1-, 2- or 4-byte values, encoded by the endpoint |
| `write_config` | Optional write callback; absent means read-only configuration |
| `request` | Receives queue index, negotiated features, borrowed segments and used length |
| `reset` | Optional serialized callback when the guest writes status zero |

All advertised queues must be ready before DRIVER_OK. This is a deliberately
limited endpoint contract, not a general VirtIO requirement: endpoints with
optional queues need an explicit required-queue policy before using this API.
The current one-queue block and two-queue network/GPU layouts configure every
queue. Packed rings, indirect descriptors, EVENT_IDX and unsupported transport
features are not offered; mapping rejects unsupported transport bits 24 through
41. In particular, [VirtIO 1.3 sections 4.2.5 and 6](https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html)
reserve ADMIN_VQ (bit 41) for future MMIO use. Section 2.2 also reserves bits
42 through 49 for future extensions; mapping rejects all eight before installing
an MMIO region. Device features may
be optional. The block adapter still requires RO for immutable media and allows
the driver to decline FLUSH on writable media.

Queue metadata must be disjoint across ready queues, including host backing
aliases at different guest addresses. Payloads cannot alias another active
queue's metadata. The existing split-ring checks continue to validate a queue's
own ranges, descriptor chains, permissions and ring indices before callbacks.

## Service, interrupts and reset

Guest queue notification services the selected queue. A host event loop can
call `skr_virtio_mmio_poll()` to service all ready queues after receiving backend
events, including while the guest CPU waits for I/O. Each call processes at most
one configured queue's worth of chains per queue and returns the completed
chain count. All CPU, service, backend event delivery and configuration changes
must be serialized by the caller; this code creates no threads or locks.

`skr_virtio_mmio_connect_irq()` reports the initial level and subsequent level
transitions. Used-buffer and configuration interrupts share a status register;
acknowledging one leaves the other asserted. `skr_virtio_mmio_config_changed()`
increments the configuration generation and, after DRIVER_OK, raises the config
interrupt. The endpoint owns its changed configuration data. Reset calls the
endpoint reset hook, clears transport/queue/IRQ state and keeps the mapping and
endpoint identity intact. Reset does not erase arbitrary guest buffers.

On COMPLETE, the request callback commits its operation and reports only the
initialized prefix of the device-writable segment sequence. A pure transmit
operation reports zero. BLOCKED leaves both guest and device state unchanged,
so a later poll can retry without duplicating an accepted operation. DEVICE_FAILED
also leaves callback-owned state and guest buffers unchanged; the transport
then sets NEEDS_RESET and raises a configuration interrupt. Borrowed segment
pointers cannot be retained or used from another thread.

An operation submitted asynchronously to a host renderer cannot subsequently
return BLOCKED under this contract. Such an operation needs either synchronous
bounded completion within the callback, or a separately designed pending
operation extension. This transport change does not claim that extension.

## Validation

`make build/virtio-mmio-endpoint && build/virtio-mmio-endpoint` exercises a
neutral two-queue endpoint with writable configuration, optional feature
negotiation, retry without ring movement, queue independence, peer alias
rejection, shared IRQ acknowledgement, generation changes and reset. Device ID
16 in that fixture tests identifier neutrality only; it is not a GPU device.

The existing block, split-ring, MMIO, x86 translated-machine and raw file
OUT/FLUSH/reopen/IN regressions pass without test-source changes. The new
endpoint suite also passes AddressSanitizer and UndefinedBehaviorSanitizer.
LeakSanitizer cannot run in this executor's ptrace environment; its failed first
invocation is retained and the sanitizer retry explicitly disables leak checks.
Exact commands, original output and source hashes are in
`docs/evidence/p1-virtio-mmio-20261218/validation.json`.

The focused follow-up in `admin-vq-validation.json` verifies that offering bit
41 is rejected before mapping. The new witness fails against the original
common transport and passes after widening its unsupported-feature mask.
