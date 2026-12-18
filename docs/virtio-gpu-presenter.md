# Optional native presenter for standard virtio-gpu

The host renderer adapter can connect the existing standard virtio-gpu scanout,
flush and cursor commands to an already-open native output. The portable device,
guest wire ABI and guest packages are unchanged. The new interface belongs to
`tools/virgl/virtio_gpu_virgl.h`; it has no EGL, DRM, window-system or board types.
The default runner still advertises one disconnected scanout and never opens a
physical output implicitly.

## Attachment and ownership

`SkrVirglPresenter` supplies a host context, one to sixteen actual display
rectangles, and five mandatory callbacks: `set_scanout`, `present`, `cursor`,
`release` and `reset`. Partial callback sets, zero dimensions, dimensions above
16,384, and coordinate overflow are rejected before attachment. The adapter
copies the descriptor; the host context and native output must outlive close.

`ReplayGpuOptions.presenter` selects that sink. `egl_display`, if non-null,
borrows its owner's already initialized EGLDisplay; `device_index` must then be
zero. The provider creates and owns its own pbuffer and contexts. It neither
initializes nor terminates the borrowed display. The owner closes its native
output and terminates the display only after `replay_gpu_close()` returns.
Software devices and renderer identities remain rejected unless the explicit
software test option is set, including when a display is borrowed.

The runner advertises connected rectangles only after renderer initialization
and complete sink validation. MMIO mapping remains the last fallible attachment
step. Failure unwinds the renderer and its contexts without terminating an
external display or retaining a live mapped endpoint. This interface is also
usable by other host output APIs through the standalone adapter and its explicit
renderer-resume callback.

The first attempted upstream renderer initialization fixes GL versus GLES for
the process. Reattachment with that same API is supported. A later API change
is rejected before renderer initialization: pinned upstream 1.3.0 retains its
format table after cleanup. This restriction does **not** prevent the output
owner from using another API for its separate native context.

## What callbacks receive

The texture snapshot contains the resource ID, actual upstream GL texture ID,
VirGL target and format, dimensions, and actual renderer flags. It is borrowed
for that invocation; callbacks may copy metadata but must not retain its address
or access guest RAM. Only single-layer, single-sample 2D textures are accepted
for scanout and cursor import. Resource accounting remains bounded by the core
limits; the adapter retains at most 4,096 metadata records.

`set_scanout` binds a resource and its crop, or disables the output when texture
is null. `present` receives the same crop and resource-space damage for every
scanout currently bound to the flushed resource. The host may repaint the full
crop; damage does not assert that a partial repaint occurred. Flushing an
unbound resource does not invoke presentation.

Cursor updates select a 64 by 64 texture and hotspot. Moves retain that selected
resource and hotspot; ignored wire fields cannot switch ownership. Null texture
hides the cursor. Coordinates keep their 32-bit wire representation; native
consumers handling Linux negative cursor coordinates use signed-32 conversion.
The standard little-endian Linux cursor format is B8G8R8A8_UNORM, with
premultiplied alpha. Native sinks validate the color formats they actually
support. Cursor compositing belongs to the host sink, not the CPU translator.
See original Linux [virtgpu_plane.c](https://github.com/torvalds/linux/blob/v6.8/drivers/gpu/drm/virtio/virtgpu_plane.c)
and the DRM [blend-mode contract](https://github.com/torvalds/linux/blob/v6.8/drivers/gpu/drm/drm_blend.c).

Crop and damage remain unchanged resource coordinates, and
`VIRGL_RESOURCE_Y_0_TOP` remains a separate flag. Rotation, scaling and physical
input-coordinate mapping belong to the native output owner. The adapter applies
no hidden flip or panel rotation.

### Orientation reference and its limits

QEMU v10.0.0 [virtio-gpu-virgl.c](https://github.com/qemu/qemu/blob/v10.0.0/hw/display/virtio-gpu-virgl.c)
passes the original crop and a separate Y_0_TOP flag to the display frontend.
Its window frontends [GTK](https://github.com/qemu/qemu/blob/v10.0.0/ui/gtk-egl.c)
and [SDL](https://github.com/qemu/qemu/blob/v10.0.0/ui/sdl2-gl.c) call
`egl_fb_blit(..., !y0_top)`. The [EGL helper](https://github.com/qemu/qemu/blob/v10.0.0/ui/egl-helpers.c)
uses source y endpoints `(y, y+h)` without a flip and `(y+h, y)` with a flip,
blitting into a bottom-origin GL window.

For a full image and destination coordinates measured from the top left,
normalized texture y is therefore `Y_0_TOP ? 1-v : v`. Headless readback uses
the opposite flip because the next operation writes a top-first CPU surface;
it must not be copied directly into a native window presenter.

Those QEMU GTK/SDL pure-texture paths retain the crop values but do not apply
them in `egl_fb_blit`; that helper applies an offset crop for DMA-BUF metadata.
Consequently this code does not claim that a nonzero crop shader formula was
qualified by that QEMU path. A native sink must verify its top-left crop
interpretation using an asymmetric image before accepting cropped physical
output. The portable controls verify exact forwarding of nonzero crop and
damage, not a physical output transform.

## Context and resource lifetime

All calls run on the same serialized guest/service thread. Before and after each
sink callback, including an error return, the host resume function selects the
renderer API and calls upstream `virgl_renderer_force_ctx_0()`. The pinned
[renderer implementation](https://gitlab.freedesktop.org/virgl/virglrenderer/-/blob/ca50e008863837e094747a69974dde3ae148aeaa/src/vrend/vrend_renderer.c)
clears both context caches and performs the actual make-current callback.
This permits an output callback to create an EGLImage while renderer context 0
is current and then use the native owner's separate context. The callback must
not reenter the device.

The interface passes canonical upstream texture storage. It does not derive
channel conversion from a format-name heuristic. In the actual fresh GL and
GLES controls, stock BGRA cursor uploads produce the same semantic RGBA pixels,
and their texture swizzle is identity. Source sampler state is not itself a
scanout format contract: QEMU's framebuffer-blit path reads storage directly.
Native image import and any sampling state still need their own qualification.

Before a resource is unreferenced, the adapter disables every scanout and hides
every cursor using it, then calls `release(resource_id)` while the actual
upstream resource still exists. `release` must synchronously stop all imports
and native reads of that resource before returning success. A sink may retain
imports between frames only under that lifetime rule. `reset` synchronously
stops **all** image use, including after a prior callback error, before upstream
reset and shadow deallocation. A native output callback's success alone does
not prove scanout, compositor presentation, or completion of a physical frame.

Failure after a callback is consumed exactly once by the existing core. It
returns an initialized error response and quarantines the device; it never
returns BLOCKED and replays accepted output. Resource/backing state remains
pinned until synchronous reset. A failed native context restoration remains
terminal for the embedding host even after guest reset; poll/close report it.
Renderer fence polling is bounded, but a blocked native driver call still needs
the embedding process's external watchdog.

## Reproducible controls

With the same pinned upstream renderer and EGL/libepoxy dependencies used by
the existing GPU adapter:

```sh
make build/virtio-gpu-presenter
LIBGL_ALWAYS_SOFTWARE=1 build/virtio-gpu-presenter --software-test
LIBGL_ALWAYS_SOFTWARE=1 build/virtio-gpu-presenter --software-test --gles
```

The two API controls are separate processes. They exercise real upstream
resources through standard MMIO, read actual texture pixels, switch to a native
owner using the opposite API on every callback, and verify restoration. They
cover two connected outputs, raw crop/damage/flags, stock BGRA cursor pixels,
move/hide/unref ownership, a cursor retained through reset, presentation and
release failures consumed once, pinned resources at reset, partial-sink and
coordinate-overflow rejection, software rejection, and borrowed-display survival
after both failure and normal close. The unchanged offscreen and portable GPU
regressions also run. ASan/UBSan cover the new lifetime path; leak detection is
disabled because the executor's ptrace environment does not support LSan.

The [evidence packet](evidence/p1-gpu-presenter-20261218/README.md) contains exact
commands, raw stdout/stderr, hashes, the mixed-API failure, and its diagnosed
upstream format-table boundary. These are software host controls. They do not
claim a booted stock guest driver, hardware rendering, native scanout, KDE,
optical verification, or a video demonstration.
