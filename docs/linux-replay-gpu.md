# Native VirGL in the Linux replay runner

This opt-in hosted adapter exposes the standard VirtIO GPU endpoint to an
unchanged guest kernel. It reuses upstream virglrenderer and native EGLDevice
contexts. It does not contain a physical GPU driver, guest Mesa patches, a
compositor, or a connected display. The first integration gate is an offscreen
render device; physical presentation is a separate native backend task.

The portable command, memory ownership and failure contracts remain in
[virtio-gpu.md](virtio-gpu.md). This change adds the hosted connection and shares
the existing replay event service with the native libslirp network backend.

## Explicit selection

The normal replay targets retain their previous dependencies and behavior.
Only the following optional targets link EGL/epoxy and upstream VirGL:

| Target | CPU execution | Available native adapters |
| --- | --- | --- |
| `build/ld16-reference-gpu-virgl` | Hosted reference | GPU |
| `build/ld16-reference-net-gpu` | Hosted reference | GPU and libslirp |
| `build/aarch64/ld16-fixed-replay-gpu-virgl` | ARM64 native fixed cache | GPU |
| `build/aarch64/ld16-fixed-replay-net-gpu` | ARM64 native fixed cache | GPU and libslirp |

Linking an adapter does not enable it. The CLI must include
`--gpu-virgl=gl` or `--gpu-virgl=gles`. `--gpu-device=N` selects an EGLDevice
enumeration index from 0 through 63; the default is 0. An absent device, missing
extension, failed context or rejected renderer aborts setup before guest entry.
Duplicate or incomplete options are rejected.

Software EGL devices and recognizable software renderer names are refused by
default. `--gpu-software-test` is an explicit software control, must accompany
`--gpu-virgl`, and is recorded along with the observed renderer identity. A
successful software control is not evidence of physical GPU acceleration.
The provider accepts any native hardware vendor that supplies the required API;
it does not hard-code NVIDIA or the Switch into the device or CPU core.

Example with a prebuilt host runtime and an original guest kernel/initramfs:

```sh
./build/ld16-reference-gpu-virgl /path/to/stock-bzImage /path/to/initramfs \
  1536 3200000000 reference --profile16 --gpu-virgl=gl
```

For native ARM64, select the ARM64 target and `native` execution. Load its
dependencies through the existing private runtime loader/library path. The
runner does not install libraries, load kernel modules, change firmware search
paths or acquire a physical display. Those are host provisioning responsibilities.

## Standard guest interface

| Device | MMIO window | PIC IRQ | Standard device ID |
| --- | --- | --- | --- |
| Root disk, if selected | `0xf0000000`, 512 bytes | 5 | 2 |
| Immutable media, if selected | `0xf0001000`, 512 bytes | 6 | 2 |
| Virtual Ethernet, if selected | `0xf0002000`, 512 bytes | 7 | 1 |
| GPU, if selected | `0xf0003000`, 512 bytes | 9 | 16 |

The runner adds `virtio_mmio.device=512@0xf0003000:9` before a custom command
line's bootloader delimiter. No guest kernel source or package is modified.
An original distribution `virtio_gpu` driver can discover the standard MMIO
device when the distribution enables command-line VirtIO MMIO discovery and
provides its original GPU module and dependencies. Actual distribution driver
initialization and Mesa rendering remain integration gates; a synthetic CLI
test is not a Linux boot result.

The device reports two actual renderer capsets and one disconnected scanout
slot. `GET_DISPLAY_INFO` returns no connected outputs. Neither an EGL pbuffer
nor an allocated resource is advertised as a working monitor. A future native
presenter must first establish real output ownership and satisfy the existing
scanout, flush and cursor callback contract.

## Native provider and service ownership

`tools/virgl/egl_device.c` adapts the already qualified Exoboot MIT EGLDevice
context provider. It creates a 64 by 64 offscreen pbuffer, obtains the actual
OpenGL/OpenGL ES vendor, renderer and version, and supplies upstream VirGL's
context and fence callbacks. Context version fallback remains the provider's
normal API negotiation. It requests neither VirGL's EGL winsys nor asynchronous
fence/thread synchronization modes. Its callback table stays alive until
renderer cleanup.

Upstream renderer state is process-global. The adapter permits one owner and
requires caller serialization. It initializes contexts and GPU state before the
final MMIO mapping operation; a failed mapping unwinds that state and releases
the owner. A second attachment cannot replace a live renderer. All native
identity, error and lifecycle messages go to the caller's log (`stderr` in the
CLI), while guest COM1 alone uses `stdout`.

The existing `ReplayConfig.service` hook is reused. GPU queues are polled first
on the same thread that runs the guest CPU. A pending GPU interrupt disables the
network service's optional idle wait; otherwise libslirp retains its existing
10 ms ceiling. The GPU itself has no pending asynchronous CPU writer or wait
worker. Its commands finish synchronously under the portable endpoint contract.
A GPU-only service can exhaust the existing runner-call limit quickly when a
synthetic guest executes an interruptible HLT without timers or further events;
it does not manufacture retired instructions, time or asynchronous progress.

Every backend mutation is completed or quarantined by the existing bounded
VirGL adapter. The five-second fence deadline is checked between native calls;
it cannot preempt a native driver call that itself blocks. Physical qualification
still needs an external whole-process watchdog. Backend failures consume an
already submitted request exactly once and keep shadows alive until reset.

The native fixed cache copies a fresh executable view before block lookup and
compares it byte for byte with the cached view (`fetch_paged` in
`source/x64_run.c`, `skr_x64_fixed_cache_match` in
`source/x64_native_fixed_cache.h`). Serialized device writes are visible to the
next block lookup, including host aliases. This is not permission for concurrent
DMA into guest RAM; asynchronous writers remain outside the contract.

At shutdown, guest execution must already have stopped. The adapter disconnects
IRQ callbacks and lowers IRQ9, resets the renderer before freeing device-owned
shadow allocations, cleans up the renderer's contexts, and then destroys its
EGL context, pbuffer and display connection. Only afterward may the runner
release guest RAM. The existing mapping must never be accessed after close.

## Build and verification

Build with upstream virglrenderer 1.3.0 and epoxy development interfaces:

```sh
make build/ld16-reference-gpu-virgl
make build/ld16-reference-net-gpu
```

`VIRGL_CPPFLAGS` and `VIRGL_LDLIBS` accept an extracted private dependency tree;
the defaults use pkg-config. The combined target also accepts the existing
`SLIRP_CFLAGS` and `SLIRP_LIBS`. ARM64 builds use `CROSS_CC`. Do not accidentally
link host architecture libraries into a cross build. The evidence records the
exact private paths, compiler arguments and source hashes.

The focused host control is `make check-gpu-virgl` in a Mesa software test
environment. It covers real renderer texture upload/readback and fences through
MMIO, IRQ9 assertion and acknowledgement, actual capset queries, disconnected
display reporting, singleton ownership, occupied-window rollback, and cleanup
while a context, resource and attached shadow remain alive. The combined CLI
test executes synthetic x86 instructions that read four distinct device IDs;
it checks that host EGL logs never contaminate guest serial output. It also
checks default software rejection and GL/GLES selection.

The existing base and network CLI suites passed unchanged. The new host adapter
passed AddressSanitizer and UndefinedBehaviorSanitizer with LeakSanitizer
explicitly disabled because of the already recorded executor/ptrace limitation.
Raw logs and commands are in
[the runner evidence directory](evidence/p1-gpu-runner-20261218/).
These are host software controls, with no stock guest, presentation, FPS or
physical acceleration claim for the new runner integration.

Primary implementation references:

- [Upstream virglrenderer 1.3.0 API at the pinned commit](https://gitlab.freedesktop.org/virgl/virglrenderer/-/blob/ca50e008863837e094747a69974dde3ae148aeaa/src/virglrenderer.h).
- [Linux 6.8 original VirtIO GPU wire definitions](https://github.com/torvalds/linux/blob/v6.8/include/uapi/linux/virtio_gpu.h).
- [Khronos EGL_EXT_platform_device specification](https://registry.khronos.org/EGL/extensions/EXT/EGL_EXT_platform_device.txt).
