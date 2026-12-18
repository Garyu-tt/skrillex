# Optional native output owner

`tools/linux/replay_host_output.h` is a link-time interface for the embedding
host to open and own an output backend. A build explicitly defines
`SKR_REPLAY_HOST_OUTPUT` together with `SKR_REPLAY_GPU_VIRGL` and links its own
`replay_host_output_open/close`. Default targets do not link these functions or
open any output. CPU translation and the portable VirtIO device remain
independent of the physical platform and guest OS.

The user explicitly supplies `--gpu-output=HOST_OPTIONS`. The runner passes
that string to the host factory only after general CLI/image validation. The
factory must return a complete `SkrVirglPresenter` and an initialized borrowed
EGLDisplay represented as `void *`. The existing GPU adapter validates the
presenter before advertising any connected scanout. Device index must be zero
when an output owns the display. All source/render/sink callbacks remain on
the serialized host service path.

The output opens before VirGL. At shutdown the runner destroys the virtual
device's resources, VirGL contexts and borrowed EGL provider first, then closes
the output owner. Close is required after failed open and must be idempotent.
This ensures that the owning backend alone terminates its display. Native
driver calls still require an external wall-time supervisor.

Exoboot supplies a native NVIDIA EGLImage/EGLStream factory. Its platform
options and hardware qualification live in Exoboot; Nintendo or Linux driver
details do not enter this interface. Other native window-system providers can
implement the same contract.

`make check-replay-host-output` runs actual translated serial code through the
default and optional runner and validates explicit option rejection and
failed-owner cleanup. Its factory injects failures only; it does not simulate
a successful native output. Successful GPU/presenter and physical native
output qualification are separate tests.
