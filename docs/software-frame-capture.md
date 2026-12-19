# Software frame capture through the existing host-output interface

`ld16-reference-software-capture` is an optional hosted control with a real frame
receiver attached to `ReplayHostOutput` / `SkrVirglPresenter`. A stock guest sees
one connected VirtIO-GPU display after the directory, software EGL owner and
complete presenter are available. Portable devices, CPU translation, guest
drivers/packages, default runners and physical output implementations are unchanged.

This reuses the actual texture/FBO readback from `tests/virtio_gpu_presenter.c`,
the existing EGLDevice owner/borrower provider and the project's SHA256 code.
There is no new graphics driver, window framework or worker thread. Output is
explicitly labelled as a software control and cannot establish Tegra hardware
acceleration or physical panel presentation.

## Explicit selection

Build with the existing optional VirGL/EGL, libslirp and Zstd dependencies:

```sh
make build/ld16-reference-software-capture
```

The existing `VIRGL_CPPFLAGS`, `VIRGL_LDLIBS`, `SLIRP_CFLAGS`, `SLIRP_LIBS`,
`ZSTD_CFLAGS` and `ZSTD_LIBS` variables accept private dependency paths. No system
installation is required. Add these options to the normal bounded invocation:

```text
--gpu-virgl=gl
--gpu-software-test
--gpu-output=software-rgba:1280x720:120:/absolute/new/capture-directory
```

The syntax is `software-rgba:WIDTHxHEIGHT:SAVED:/absolute/new-directory`.
Dimensions must be 1–4096; `SAVED` must be 0–256; `WIDTH*HEIGHT*4*SAVED` must not
exceed 512 MiB. The directory must not exist and its parent must already exist.
An existing file, directory or symlink is refused. Tests set
`LIBGL_ALWAYS_SOFTWARE=1`, `GALLIUM_DRIVER=llvmpipe` and `LP_NUM_THREADS=1`.
The factory refuses hardware renderer identity.

Desktop OpenGL with Mesa llvmpipe is the qualified API. This host control does
not establish a stock KWin boot. A full-OS attempt still needs a fresh mutable
disk and the normal bounded run procedure. Do not change/restart an active
candidate to attach this receiver.

## Frames, bounds and reading the files

`set_scanout` and `present` read the selected crop of the actual renderer texture.
RGBA8 and JSON record resource identity, original VirGL format/flags, source crop,
damage, actual GL rectangle, monotonic time, sequence, size and SHA256. A flush
captures the entire selected crop even when its damage rectangle is smaller.

The first `SAVED` frames are immutable `scanout-NNNNNNNNNN.rgba/.json` pairs.
The receiver continues consuming frames after that archive limit and updates
`scanout-latest.rgba/.json`. Cursor images have a separate bounded archive and
latest pair. Position/hotspot, move, hide, disable, release and reset events go
to `events.jsonl`. Cursor pixels are **not composited** into scanout captures.

The 512 MiB check bounds archived **scanout payload**, not total directory usage.
Cursor archives add at most 4 MiB; latest payloads add about 64 MiB at maximum
dimensions; temporary replacement can hold another latest payload while writing.
JSON adds a bounded amount and `events.jsonl` has its own 64 MiB limit. I/O or
event-limit failure produces a backend error requiring factory close/reopen.
A dropped frame never receives a success result.

Files are written to exclusive `.partial` paths. Archived files are linked into
place without replacement. Latest files are individually renamed, JSON last.
**The latest RGBA/JSON pair is not atomic as a pair.** A concurrent reader must
read JSON, read RGBA, verify size/SHA256, then confirm JSON is unchanged; retry
if a check fails. Partial files remain failure evidence. Latest frames can be
historical after disable/reset, so consult the event log before treating them
as the current output.

## Coordinates, GL state and ownership

Source/damage coordinates follow the existing resource-space contract. With
`VIRGL_RESOURCE_Y_0_TOP`, GL crop Y is
`resource_height - source_y - source_height`, matching the pinned upstream
VirGL transfer/storage convention. Bytes retain `glReadPixels` row order and
metadata retains the unchanged orientation flag. There is no guessed BGRA swap,
sampled texture swizzle, host rotation or second row conversion. A viewer must
interpret the recorded orientation explicitly.

The temporary read framebuffer and pixel-pack buffer binding, alignment, row
length and skip offsets are isolated and restored, including on failure. No
borrowed texture/guest pointer, GL name/import or resource backing survives a
callback. Only copied RGBA bytes and numeric binding IDs are held. Release
requires unbinding; reset clears IDs and frees copied pixels synchronously,
including after failed presentation. The runner closes the VirGL borrower
before the EGL owner. Close is idempotent; failed open retains owned state for
the existing cleanup path.

## Focused qualification

```sh
make check-software-output
```

Tests read actual Mesa textures and compare every pixel of nonuniform crops,
with non-identity sampled swizzle and non-default PBO/pack state. They cover
top-origin crop mapping, unchanged flags, continued latest capture after the
archive bound, cursor lifetime/signed-position bits, existing-path refusal,
bounds refusal, write-failure quarantine and cleanup. Python independently
verifies every saved payload's SHA256 against its JSON.

A separate section creates actual upstream VirGL 2D RGBA/BGRA resources via the
existing standard split-ring fixture, uploads distinct guest bytes, selects a
crop and verifies every captured pixel. It checks owner survival after borrower
cleanup. This is host-renderer/virtual-device evidence; the fixture is not a
booted guest OS.

The tiny translated CLI control checks unchanged default output, explicit
software selection with one connected scanout, refusal of an existing directory,
and refusal without `--gpu-software-test`. It sends no GPU drawing commands and
therefore correctly produces zero captured frames. None of these controls is
a KDE or physical hardware acceptance result.
