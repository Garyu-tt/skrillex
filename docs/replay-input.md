# Explicit native input in the Linux replay runner

The optional runner backend connects up to two explicitly named Linux evdev
devices to separate standard VirtIO input endpoints. It reuses the
[portable input core and libevdev adapter](virtio-input.md). Each guest endpoint
retains its native device's capabilities; a touch device and a gamepad do not
become a synthetic combined controller. The guest uses its existing VirtIO
input driver. No guest kernel or application modification is required by this
interface.

## Build and invocation

The ordinary runner has no libevdev dependency. Build an optional target against
an existing libevdev installation:

```sh
make build/ld16-reference-input-evdev
make build/ld16-reference-net-gpu-input
```

The combined target also needs the existing libslirp and VirGL backend build
dependencies. `LIBEVDEV_CFLAGS` and `LIBEVDEV_LIBS` can select a private libevdev
installation. The corresponding native AArch64 targets are
`build/aarch64/ld16-fixed-replay-input-evdev` and
`build/aarch64/ld16-fixed-replay-net-gpu-input`.

Add `--input-evdev PATH` once or twice to the usual runner arguments. For example,
after independently identifying the actual native nodes, use
`--input-evdev /dev/input/event3 --input-evdev /dev/input/event6`.
Event numbers are not persistent device identities: the runner does not infer a
device from its number, discover nodes or select a device automatically.

| Argument order | MMIO resource | Legacy IRQ | VirtIO device ID |
| --- | --- | --- | --- |
| First path | `0xf0004000`, 4 KiB | 10 | 18 |
| Second path | `0xf0005000`, 4 KiB | 11 | 18 |

The runner adds the corresponding standard
`virtio_mmio.device=4K@0xf0004000:10` and
`virtio_mmio.device=4K@0xf0005000:11` kernel parameters before any existing `--`
separator. Its existing block, network and GPU resources remain separate.
An overlong command line fails before opening a native input path.

No input device is opened when the option is absent. Empty, missing, duplicate
or more than two paths are rejected. Two names resolving to the same inode or
character device are rejected after opening and identifying both descriptors.
The input option is unavailable in the default build and in host measurement
mode.

## Service, state and lifetime

`tools/linux/replay_input.c` opens each named path read-only with `O_NONBLOCK`
and `O_CLOEXEC`, and owns that descriptor until cleanup. The existing libevdev
adapter supplies discovery capabilities and a complete current-state report.
There is no exclusive grab, injected native event, native feedback, kernel
driver configuration or device discovery.

One `input_native_capabilities` JSON record per device preserves its native
path, name, serial, IDs, property and event bitmaps, and absolute-axis ranges.
Strings and bitmaps are byte-exact hexadecimal values. Attach and close records
identify the MMIO resource, IRQ, service count, reports, delivered events,
pending events and state resynchronizations.

Guest execution, native polling, input queue service and teardown share the
runner's existing serialized service loop. Each call pumps at most 256 native
events from each device. Idle waiting is at most 10 ms for the whole loop;
when network service owns that wait, input service is nonblocking. Queued input,
reset recovery or an outstanding input IRQ suppresses the input wait. Each
endpoint independently asserts IRQ 10 or 11 and acknowledges only its own
interrupt status.

The portable adapter handles complete reports, backpressure, native
`SYN_DROPPED` and guest-reset state recovery. A persistent native error stops the
runner with a recorded failure. Setup failure and ordinary cleanup release all
opened descriptors; cleanup first disconnects and lowers the device's IRQ.
Machine mappings must not be used after teardown.

## Verification scope

```sh
make check-input-evdev
make build/aarch64/replay-input
qemu-aarch64 -cpu cortex-a57 build/aarch64/replay-input
```

The runner unit test uses real libevdev capability/state APIs and real owned
nonblocking pipe descriptors. Only native open/event boundaries and polling
are replaced by a test fixture. It checks two capability snapshots, independent
event queues and IRQs, complete event bytes, guest-reset recovery, poll bounds,
descriptor ownership and failure cleanup. It opens no physical input node.

The CLI test executes synthetic x86 instructions through the real hosted
runner to read both standard MMIO devices and their actual command-line
resources. It also checks the unchanged no-input path, parser failures,
rejection of a regular file by real libevdev, and partial-setup cleanup. The
fixture target `ld16-reference-input-test` is distinct from every production
runner target.

These gates validate runner wiring and its protocol boundary. They do not
establish that a standard Linux guest driver, desktop or physical user input
has exercised this integration. That next gate must use the unchanged guest
driver and actual events from the explicitly chosen host devices. A third
endpoint for an IMU is not implemented by this two-device runner.
