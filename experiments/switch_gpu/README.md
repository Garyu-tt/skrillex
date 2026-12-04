<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Switch GPU smoke experiment

This optional, standalone homebrew target exercises two public deko3d paths on a
Nintendo Switch:

1. An offline-UAM compute shader writes 64 deterministic `uint32_t` values to an
   SSBO. The storage input variant first reads a separate CPU-populated SSBO.
   The CPU reads a CPU-uncached mapping after a GPU fence signaled with
   `flush=true` and checks every word plus a byte-wise FNV-1a checksum.
2. A vertex/fragment pair draws a colored triangle into a two-image 1280x720
   swapchain and submits it for presentation until **Plus** is pressed.

The background is dark green when the compute check passes and dark red when it
fails. This is an experiment, not part of the default SKRILLEX build or a claim
that arbitrary guest GPU binaries are supported.

## Build dependencies

Install the devkitPro `switch-dev` group. It supplies devkitA64, libnx, deko3d,
UAM, `nacptool`, and `elf2nro`. The tested host package/tool versions were:

- devkitA64 GCC 16.1.0
- libnx 4.12.0
- deko3d 0.5.0
- UAM 1.1.0

For a devkitPro pacman installation, the normal dependency command is:

```sh
dkp-pacman -Syu --needed switch-dev
```

Set `DEVKITPRO` to the installation root, make its tool directories visible on
`PATH`, and build from this directory:

```sh
export DEVKITPRO=/opt/devkitpro
export PATH="$DEVKITPRO/devkitA64/bin:$DEVKITPRO/tools/bin:$PATH"
make
```

The tested Windows/devkitPro invocation from PowerShell is:

```powershell
$env:DEVKITPRO = 'C:/devkitPro'
$env:PATH = 'C:/devkitPro/devkitA64/bin;C:/devkitPro/tools/bin;C:/devkitPro/msys2/usr/bin;' + $env:PATH
& 'C:/devkitPro/msys2/usr/bin/make.exe'
```

UAM runs only on the build host. The generated `.dksh` files are packaged into
RomFS, so the NRO does not compile shaders or access the network at runtime.

The output is `switch_gpu_smoke.nro`. `make tool-versions` prints the compiler
and UAM versions. `make clean` removes generated outputs.

From the repository root, `make switch-gpu-spirv` builds
`experiments/switch_gpu/switch_gpu_spirv_smoke.nro`. This target also needs
Python 3 and SPIRV-Tools (`spirv-as` and `spirv-val`). The translator consumes
the assembled SPIR-V compute kernel and produces GLSL for UAM. The two
executables share the CPU oracle, buffer layout and triangle shaders, so
their compute readbacks have the same expected 64 words and checksum.
`make shader-compute` generates only the translated GLSL. See
[SPIR-V compute lowering](../../docs/spirv-compute.md) for accepted forms.

`make switch-gpu-spirv-input` builds
`experiments/switch_gpu/switch_gpu_spirv_input_smoke.nro` from the storage input
fixture. `make shader-compute-input` generates only its translated GLSL.

## Manual hardware run

No physical Switch is available in this repository's automated environment.
Building an NRO therefore proves only that the public APIs and toolchain agree;
it does not prove execution, GPU readback, scanout, or visual correctness.

1. Calculate and record the NRO SHA-256.
2. Copy the NRO to `sdmc:/switch/`.
3. Launch it through an existing homebrew environment that provides sufficient
   application memory and GPU resources.
4. Confirm a colored triangle remains visible. A dark green background means
   the compute check passed; dark red means it failed.
5. Press **Plus** to exit cleanly.
6. Preserve a photo or capture of the triangle, the firmware version, launch
   environment, exact NRO hash and the log. The GLSL build writes
   `sdmc:/switch/skrillex-gpu-smoke.log`. The two SPIR-V builds write
   `sdmc:/switch/skrillex-gpu-spirv-smoke.log` and
   `sdmc:/switch/skrillex-gpu-spirv-input-smoke.log`, respectively. All variants
   try the root of the SD card when the preferred log path is unavailable.

The log intentionally distinguishes `present_submitted=PASS` from
`visual_display_result=MANUAL_EVIDENCE_REQUIRED`: a successful API submission is
not itself proof that the display scanned out the expected pixels.

Compute, first-frame, and final-drain fence waits are bounded to five seconds.
Destroying a healthy deko3d queue would itself perform an unbounded idle wait.
Therefore, after a fence timeout the program records
`cleanup_mode=process_teardown_without_deko_destroy`, makes no further deko3d
calls, returns from `main`, and relies on Horizon process teardown to reclaim the
intentionally abandoned GPU objects. This is a failure-only resource leak, not a
successful cleanup claim. If deko3d instead reports that a queue is in error
state, the program follows the stricter API rule that `dkQueueDestroy` is the
only subsequent operation on that queue.

See [HARDWARE_EVIDENCE.md](HARDWARE_EVIDENCE.md) for the acceptance record and
[THIRD_PARTY.md](THIRD_PARTY.md) for dependency provenance.

## Expected compute result

The GLSL and original SPIR-V variants use invocation index `i` in `[0, 63]`
as the shader operand. The input variant logs `compute_source=SPIR-V-INPUT`,
binds its CPU-populated input at binding 1 and writes to binding 0. Its
operand is `(i * 0x9e3779b9) XOR 0xa5a5a5a5`, with input hash `6fdc51c4`.
The two storage ranges use separate offsets after command memory. The CPU
orders the input stores before submission, and the command list invalidates
GPU shader and L2 caches before dispatch.

For each operand, both CPU and GPU evaluate unsigned
32-bit arithmetic:

```text
((operand * 0x01020305) + 0x2468ace0) XOR 0x13579bdf
```

The application compares all 64 words. It also computes FNV-1a over each word's
four little-endian bytes and writes expected/actual hashes and mismatch count to
the evidence log. The expected hash is `92650bf6` for the first two variants
and `0cef2ec0` for the storage input variant. The fence is explicitly
signaled with `flush=true`; this is
the deko3d-documented operation that makes dirty `GpuCached` writes observable
to the CPU. `CpuCached` memory is deliberately not used for GPU-to-CPU traffic.
