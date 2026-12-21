# Cold VirtIO GPU checkpoint experiment

This test checks a single synthetic boundary before the first guest MMIO dispatch to a GPU that the host has already attached. The test uses the portable Skrillex GPU, MMIO, split queue, machine and PIC code with the existing regression backend. It runs on one CPU thread in one process. It never opens a graphics device, initializes a renderer or loads guest data.

## Reproduce

Run `sh run.sh` from this directory on Linux with Git, GCC, GNU ld, ASan/UBSan, an AArch64 GCC cross compiler and qemu-aarch64. The script checks source blobs against Skrillex commit `b419968c71bd9420899c24bbfaaba47643a986a8`. It compiles into a temporary directory and runs the normal build, the diagnostic submit counters build, the instrumented diagnostic build and a static AArch64 diagnostic build under QEMU Cortex-A57. The last three modes produced identical checks and RAM digests. The recorded output is in [results.txt](results.txt).

## Exact accepted state

- The caller has stopped between completed operations with no active service or callback. A link-time wrapper records any guest MMIO read or write reaching the mapping, including requests rejected by the callback. That history must be known and empty. The fixture uses the regression addresses for RAM and MMIO, 0x1900000000 and 0x40000000. A Linux replay would need its own exact map, including GPU MMIO at 0xf0003000.
- The GPU advertises device 16, VIRGL, the transport's VERSION_1 feature, two queues and 16 bytes of config. All negotiated features, selectors, status, interrupt bits, generation, queue layouts, bindings and progress are clear. A single 1280 by 720 display has enabled=1 and events=1. The endpoint has the default limits and exact regression capset metadata and bytes for each supported version.
- IRQ9 is low with no pending or in-service request. This standalone PIC profile sets only IRQ9 level-triggered, unmasks IRQ9 and the cascade, and has no other activity. Validate the PIC before connecting the transport because connecting immediately drives the line. In a larger checkpoint preserve all unrelated PIC state independently.
- All guest GPU statistics, error latches and diagnostic submit totals, including reset count and overflow where compiled, are clear. There are no contexts, resources, shadows, backing entries or retained sizes. The synthetic host evidence also excludes pending work, adapter resource lists, scanout and cursor bindings, pending captures, cached imports, callbacks, fence state and failures. Missing evidence refuses admission.
- The runner's empty service polls are independent of guest commands. The fixture executes exactly three empty polls and saves their count as a little-endian 64-bit integer. A real cut needs the observed count and matching service schedule. Three is specific to this experiment.

## Comparison

The cut contains 131072 bytes of synthetic RAM and the poll count. The test retains an expected RAM digest separately and rejects modified RAM or poll bytes. No native structs or pointers cross the cut. The second branch allocates a separate machine, RAM, transport, PIC, GPU core and backend. Both branches read the initial configuration, reset and negotiate, request display info and capset 2 version 2, then move the cursor. Each request must raise IRQ9 with PIC vector 0x71, be accepted, clear through MMIO acknowledgement, and complete both PIC EOIs. The final RAM and IRQ traces must match. Control and cursor completion counts must be 2 and 1, with three commands, one mutating finish and four total service polls.

The normal run rejects 56 independent state mutations. The diagnostic builds add five submit counter mutations. Separate cases reject a selector round trip, a reset with zero commands, an identical display update after mapping, a live backing attachment, and the same device after a later reset. The last case retains six lifetime commands even after the endpoint releases the backing.

## Limits on a Linux replay

The order in `tools/linux/replay_gpu.c` matters. The host initializes EGL and the renderer, then configures displays before mapping the transport. In `source/virtio_gpu.c` the display call sets the event bit. In `source/virtio_mmio.c` the generation increment is skipped until the transport has a machine. Configuring the same display again after mapping changes generation even with driver status zero. A disconnected presenter has a different baseline and is outside this test.

The test reads private GPU state by compiling the implementation into the fixture. The extra host evidence fields are synthetic inputs. They provide no automatic visibility into upstream VirGL, native EGL or a presenter. Before a production cut, require trustworthy first-access history, an independently verified fresh presenter and renderer, matching build and device identity, GL or GLES choice, exact capset bytes, topology and output settings. Compare EGL bootstrap counters with an observed clean baseline because renderer startup can already create host contexts. Check for zero guest activity since that baseline, no retained resources, fences, imports or output work, and no callback or restoration failure. A fresh process avoids the upstream format table retained after cleanup. Preserve diagnostic and output counters separately if applicable.

This fixture cannot import a live renderer or prove any existing Linux execution reached the boundary. It exercises no CPU instruction replay, external clocks, storage, native capture or real rendering. A broader checkpoint still requires an atomic whole-machine cut and independent validation of those components. A status of zero, empty queues or zero submit counters in isolation leave prior MMIO activity unknown.
