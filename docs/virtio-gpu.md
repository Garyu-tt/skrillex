# Standard virtio-gpu endpoint and upstream renderer adapter

This slice connects standard virtio-gpu requests to a host renderer through the
common modern MMIO transport. The real-renderer test sends control commands
through guest RAM descriptors, receives the used-ring completions, and checks
pixels returned through resource backing. Both OpenGL and GLES tests pass with
unmodified upstream virglrenderer 1.3.0 and the executor's explicit software
renderer. It is a **transport harness**, not a booted guest OS or physical
display result. The separate Exoboot native VirGL qualification on Tegra X1 does
not automatically qualify this new transport on that device.

Guest distribution kernels, Mesa and applications are unchanged. The intended
guest uses its standard virtio-gpu DRM driver and VirGL Mesa driver. Host GPU
drivers and context creation remain native platform services; the portable
endpoint contains no Switch, NVIDIA, Linux, EGL or OpenGL calls.

## Protocol and advertised capabilities

The wire layout follows [VirtIO GPU, section 5.7](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html)
and the [Linux v6.12 UAPI header](https://github.com/torvalds/linux/blob/v6.12/include/uapi/linux/virtio_gpu.h).
The endpoint uses device ID 16, queue 0 for control and queue 1 for cursor
commands. The common transport supplies VERSION_1. The endpoint offers only
VIRGL; EDID, UUID, blob resources, shared host-visible memory, CONTEXT_INIT,
multiple timelines and Vulkan/Venus are not advertised. The bounded direct
split-ring transport has the constraints documented in
[virtio-mmio-endpoints.md](virtio-mmio-endpoints.md).

| Route | Implemented behavior |
|---|---|
| Configuration | `events_read`, write-to-clear `events_clear`, scanout count, actual backend capset count |
| Display discovery | All sixteen standard response entries initialized; configured connected modes only |
| Capsets | Index/ID/version/size validation; bytes supplied by the actual renderer |
| Contexts | Create, destroy, attach and detach resources; bounded ID/lifetime table |
| Resources | Standard 2D and legacy 3D create/unref; bounded backing scatter lists |
| Transfers | To-host 2D, to/from-host 3D; standard offset/box/stride fields |
| Submission | Standard SUBMIT_3D header followed by copied, aligned, endian-decoded command dwords |
| Fences | Full 64-bit guest IDs echoed only in the completed response; private renderer sequence is separate |
| Cursor | Output-only cursor queue, matching the [stock Linux enqueue path](https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/virtio/virtgpu_vq.c); no writable response is required |
| Presentation | Optional host `scanout`, `flush`, `cursor` hooks; no connected display without a complete sink |

This is not a full virtio-gpu conformance claim. Quotas, synchronous service and
the conservative backing alias restriction below are explicit implementation
limits. Only the implemented legacy VirGL transport is offered. Capsets describe
the linked renderer; they are not generated from desired capabilities.

## Ownership and memory checks

Initialize a zeroed `SkrVirtioGpu` with the machine, the exact transport it will
use, renderer callbacks and limits. Map `skr_virtio_gpu_endpoint()` with
`skr_virtio_mmio_map_device()`. Keep the machine, transport, endpoint and guest
RAM alive and serialize CPU execution, queue service, presentation updates and
renderer calls. Call cleanup only after accesses to the mapping have stopped.
As with block/split-ring DMA, the embedding CPU runtime owns invalidation of
translated-code caches for any guest memory written by the device.

Control headers can cross descriptor boundaries. The decoder does not cast
guest bytes to host structures. It checks read/write ordering, required response
capacity, overlapping writable fragments, flags, padding, command lengths,
context/resource existence, geometric bounds and resource quotas before the
corresponding operation. The common transport checks the descriptor chain and
both queue layouts first. Invalid writable aliasing or a request without enough
room for even an error header fails the queue without callback-owned mutation.
Ordinary invalid GPU commands receive standard error responses.

RESOURCE_ATTACH_BACKING stores checked guest physical ranges and allocates
separate host shadow bytes. Each range must be nonempty, non-wrapping and wholly
contained in writable/readable RAM. MMIO and read-only ranges are rejected.
Ranges cannot alias either active queue's metadata, the current command or
response, another entry, or another resource's backing. Checks use resolved host
addresses as well as validated guest addresses, so a second guest mapping of
the same ring storage is rejected too. All attached ranges are revalidated
before every mutating renderer call, covering queue-layout changes after attach.

The renderer receives **only shadow allocations**, never descriptor pointers
or guest RAM pointers. It may retain those allocations until detach/unref/reset
completes. Before a renderer mutation all backing snapshots are refreshed; after
its successful completion they are published to guest RAM. This also handles
renderer writes such as query results, which are not limited to explicit
TRANSFER_FROM_HOST commands. The [upstream query writer](https://gitlab.freedesktop.org/virgl/virglrenderer/-/blob/ca50e008863837e094747a69974dde3ae148aeaa/src/vrend/vrend_renderer.c)
writes resource IOV storage, and its fence polling checks queries before retiring
fences. A contract test checks that shadow query bytes remain invisible to the
guest until `finish` returns successfully.

The initial path deliberately copies complete backing snapshots. This is a
bounded correctness path with copy counters, not a performance result. The
recorded 29-command render fixture copies 279,168 bytes in each direction and
uses 25 renderer barriers. Sharing one guest allocation through two distinct
resource IDs is currently rejected to prevent competing shadows from overwriting
one another. Multiple contexts may share a single resource ID normally. A later
mapped-memory design must preserve DMA, synchronization and lifetime guarantees
before relaxing that limitation.

Default quotas are 1,024 resources, 64 contexts, 16,384 backing entries per
resource, 1 MiB per command, 64 KiB per capset, 64 MiB backing per resource and
256 MiB total backing. GPU allocations have separate conservative quotas of
128 MiB per resource and 512 MiB total, accounting for levels/samples and up to
16 bytes per texel; buffer resources count byte width. Defaults can be changed
by the embedding host. IDs are positive signed-32-bit values matching the
upstream legacy renderer API. Texture dimensions are bounded to 16,384 in x/y
and 2,048 in depth/array layers. The renderer remains responsible for format,
transfer-layout and opaque-command validation; the endpoint does not implement
a second graphics driver.

## Completion, failures and reset

Every accepted renderer mutation completes synchronously before its response,
including commands without a guest fence. The common split-ring contract
requires **both BLOCKED and DEVICE_FAILED to leave guest and callback-owned
state unchanged**. Neither return value is used after a renderer submission.

If submission or fence waiting fails, the endpoint consumes the chain once,
returns `RESP_ERR_UNSPEC` (or memory error where applicable), records the backend
error and enters a failed state. Further requests return errors without calling
the renderer again. A timeout does not publish partially updated shadow memory
or retry the accepted command. Existing allocations and lifetime records remain
pinned until the backend reset has stopped all access to them. Backend creation
errors use the same rule because a failed creation callback might already have
changed renderer state. The error response is not a claim that rendering
succeeded or that a timed-out GPU operation produced pixels.

Reset synchronously resets the dedicated renderer, then releases shadows,
resource/context bookkeeping and the failure latch. Renderer callbacks must not
run concurrently or retain transient command/name pointers. The optional
upstream adapter disables threaded/asynchronous fence callbacks, keeps its IOV
objects alive through detach/unref/reset, and uses an internal fence sequence
independent of the guest's 64-bit ID. Its poll deadline is checked between native
calls; a host driver call which itself blocks requires the embedding process's
watchdog. The smoke executable additionally has a 60-second process alarm.

## Upstream VirGL and native presentation

`tools/virgl/virtio_gpu_virgl.c` calls the unmodified upstream APIs for capsets,
contexts, resources, backing, transfers, submission, polling and reset. The
qualified source is [virglrenderer 1.3.0, commit ca50e008863837e094747a69974dde3ae148aeaa](https://gitlab.freedesktop.org/virgl/virglrenderer/-/tree/ca50e008863837e094747a69974dde3ae148aeaa).
Its source archive SHA256 is
`a52334a12e2994c88f4a693e0ab6c334ffc054e11da308be2c5bd3a2c30eb21f`.
This adapter is a separate optional userspace component. It does not initialize
EGL, select a physical device or install drivers. The embedding host supplies
the native context callbacks and forwards `write_fence` to
`skr_virgl_adapter_fence_completed()`.

The EGLDevice smoke fixture reuses the project's MIT Exoboot native-probe context
provider, whose exact source hash is recorded in its header. The fixed triangle
commands were produced by upstream's unchanged encoder during that probe and
are checked-in test inputs, with per-stream hashes. They do not replace a guest
driver or implement rendering.

An embedding host can explicitly register a complete `SkrVirglPresenter`. The
adapter obtains real texture IDs and dimensions through the unchanged upstream
`virgl_renderer_resource_get_info()` API; it forwards scanout crop, damage,
orientation and cursor state without a physical-platform driver. The optional
EGL provider can borrow an already initialized display from that host. Default
runner builds remain disconnected. See [the presenter and lifetime contract](virtio-gpu-presenter.md)
for context restoration, ownership, error completion and actual software controls.

Native EGLDevice/EGLOutput or a compositor-compatible sink must be qualified
separately. A texture ID does not establish a working physical display, DMA-BUF
export, Wayland session or KDE desktop.

## Reproduce the checks

The portable regression needs the normal C toolchain only:

```sh
make build/virtio-gpu
build/virtio-gpu
```

For an installed compatible upstream renderer, libepoxy and EGL development
headers, the optional smoke uses `pkg-config`:

```sh
make build/virtio-gpu-virgl-smoke
build/virtio-gpu-virgl-smoke --software-test --gles --output /tmp/virtio-gpu-gles-new
build/virtio-gpu-virgl-smoke --software-test --output /tmp/virtio-gpu-gl-new
```

For private pinned builds set `VIRGL_CPPFLAGS` to the renderer source/build,
libepoxy and EGL header include paths, and `VIRGL_LDLIBS` to the pinned renderer
and native libepoxy libraries. The exact executed arguments are preserved in
`docs/evidence/p1-virtio-gpu-20261218/final-commands.json`. Nothing is installed into the
host system. A static AArch64 contract build is available as
`make build/aarch64/virtio-gpu`; this target alone is not an ARM execution claim.

Without `--software-test`, the smoke requires NVIDIA vendor identity and rejects
software EGL devices/renderers. The explicit test flag always records
`software_test=true` and `hardware_candidate=false`, including on a machine
which might also have hardware. Output directories must be new. Artifacts include
the actual standard submit requests, renderer capsets and lossless raw RGBA
readback. `guest_os=false` and `presentation=false` are unconditional because
this executable drives a fixture, not a guest kernel or a display.

Recorded results:

- Portable contract suite: PASS, including malformed descriptors, both rings,
  host alias mappings, backing overflow/permissions, padding, resource/context
  lifetimes, publication after a fence, timeout without duplicate submission,
  failed creation and reset cleanup.
- AddressSanitizer and UndefinedBehaviorSanitizer: PASS. LeakSanitizer is
  explicitly disabled because this executor's ptrace restriction was already
  established by the common transport validation; no leak-check claim is made.
- Real upstream renderer GLES and desktop GL transport paths: PASS. Each test
  checks four complete 64×64 readbacks, capsets byte-for-byte, and a partial 2D
  transfer whose dirty rectangle is narrower than its framebuffer stride.
- AArch64 contract suite: PASS under `qemu-aarch64 -cpu cortex-a57`. The dynamic
  smoke also loads through the private ARM64 loader and libraries; its deliberately
  invalid argument returns the expected exit 2 before any native GPU access.
- Default software-device rejection: expected exit 1, no contexts created and
  no hardware success reported.

The first ARM smoke compilation rejected a discarded `write()` return value in
the signal handler under the cross toolchain's fortified headers. The final
source stores that value explicitly. The initial compiler diagnostic is retained;
the corrected final native and ARM snapshots are hashed independently. The final
ARM add-on is 77,214 bytes, SHA256
`6674909aa82d60d10d6dba821b698dea056925708044322526c7c45c957deeaa`.
It adds the executable, launcher, exact source archive and manifest and reuses
the already qualified NVIDIA EGL and upstream VirGL runtime directories. No
library, driver, firmware, system installation or physical device was changed
by this build.

After the physical operator stages the add-on in a new RAM directory, the
launcher takes **both** qualified runtime directories and then smoke arguments:

```sh
sh ./run-virtio-gpu-smoke.sh /absolute/qualified-egl-runtime /absolute/qualified-virgl-runtime \
  --gles --output /absolute/new-ram-artifact-directory
```

Omit `--gles` to select desktop GL. The physical run must leave `--software-test`
off. This command is a future operator action, not an execution result recorded
by this patch. The shared runner allocation reserved with the network lane is
MMIO `0xf0003000`, 512 bytes, PIC IRQ 9; this patch does not change the runner.

These gates establish a reviewable transport/renderer integration. Stock guest
driver loading, device discovery in the machine profile, native ARM64 execution
of this new transport, input, visible scanout, KWin and KDE remain separate
uncompleted integration gates.
