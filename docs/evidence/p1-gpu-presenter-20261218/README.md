# Presenter contract: software host qualification

Source commit: `a9993cf5150faaa3924141c68c3304498aa3281a`.
Source tree: `c3a676103730eed5799446ce8b646a1b328497fc`.
The source parent includes the separately developed explicit boot budget and
CPU fe7 SIMD changes; this qualification exercises the GPU host interface.

The final receipt is [final-controls.json](final-controls.json). It records
every executed command, environment override, exit status, duration, and raw
stdout/stderr hash. [source-and-dependencies.json](source-and-dependencies.json)
pins the production/test sources, compiler identity and actual linked renderer.
The source and API description is [virtio-gpu-presenter.md](../../virtio-gpu-presenter.md).

## Confirmed results

| Actual control | Result and boundary |
| --- | --- |
| Fresh desktop GL process | Passed actual VirGL texture pixels, two MMIO scanouts, crop/damage/flags, BGRA cursor, opposite-API native context, release/reset lifetime and single-consumption errors |
| Fresh GLES process | Passed the same controls independently; no reuse of desktop-GL renderer format state |
| Borrowed EGLDisplay | Survives rejected software/invalid-sink attachment and normal close; the owner's own context clears and reads green pixels afterward |
| Presentation error | Chain consumed once, error response returned, callback not replayed; active cursor and image remain live until reset |
| Release error | Resource still exists in the actual renderer, no retry occurs, and reset releases it only after the sink stops using it |
| Default offscreen GL/GLES | Both unchanged adapter regressions pass; display stays disconnected without an explicit sink |
| Portable GPU regression | Existing wire, descriptor, shadow, lifetime and timeout controls pass |
| ASan and UBSan | Both actual GL/GLES presenter controls pass; `detect_leaks=0` is explicit because executor ptrace does not support LSan |

Both fresh API runs use the host's explicit software device, reported as
llvmpipe. These results establish host adapter behavior. They are **not**
physical Switch runs, hardware acceleration, a guest Linux boot, native output,
optical verification, KDE acceptance, or a video demonstration. The callback
sink verifies storage through a real GL framebuffer and then switches to the
owner's opposite API; it does not pretend to present frames to hardware.

## Preserved mixed-API failure

`attempt-01` and `attempt-02` preserve the original failure. A single process
first initialized/closed desktop-GL VirGL and then initialized GLES. Desktop GL
passed. The later GLES BGRA cursor read back `[16,32,64,128]`, where the semantic
pixel was `[64,32,16,128]`, with no GL error.

This boundary is in the pinned, unchanged upstream renderer:

- [vrend_formats.c](https://gitlab.freedesktop.org/virgl/virglrenderer/-/blob/ca50e008863837e094747a69974dde3ae148aeaa/src/vrend/vrend_formats.c), `vrend_add_formats`, skips already populated format entries.
- [vrend_renderer.c](https://gitlab.freedesktop.org/virgl/virglrenderer/-/blob/ca50e008863837e094747a69974dde3ae148aeaa/src/vrend/vrend_renderer.c), `vrend_renderer_fini`, leaves the static format table in place.
- Fresh GLES registers GL_RGBA storage and performs its own BGRA transfer
  conversion. Reusing the prior GL_BGRA upload entry caused a second conversion.

The runner now fixes its renderer API at the first initialization attempt and
rejects later changes in that process. The regression checks this rejection.
Native output contexts can still use the other API: their context switching is
tested on every callback. The fresh GL/GLES controls need no guest patches,
renderer patches, color heuristic, changed expected pixels, or additional BGRA
swizzle. Both observe identity source texture swizzle
`[6403,6404,6405,6406]` (RED, GREEN, BLUE, ALPHA).

`attempt-03` contains the first successful control set before adding the final
borrowed-software rejection and live-cursor reset assertions. The top-level raw
files and `final-controls.json` correspond to the final committed source.

## Reproduction

Use the pinned renderer, EGL headers and libepoxy paths recorded in
`final-controls.json`, or a compatible installed development environment. The
new target is optional and is not part of the accepted static S27 build.

```sh
make build/virtio-gpu-presenter
LIBGL_ALWAYS_SOFTWARE=1 build/virtio-gpu-presenter --software-test
LIBGL_ALWAYS_SOFTWARE=1 build/virtio-gpu-presenter --software-test --gles
```

All new renderer operations are exercised through the unchanged standard
VirtIO-MMIO endpoint. The test binary has a 60-second external alarm in addition
to bounded renderer fence waits. A native output sink requires independent
qualification for EGLImage import, crop/orientation, synchronization, input
mapping and actual panel presentation.
