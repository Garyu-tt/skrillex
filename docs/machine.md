<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Skrillex Machine and execution profiles

The guest instruction set, guest ABI, machine model and host acceleration
are independent choices. Skrillex Machine owns the physical address map.
Frontends lift guest instructions into USIR. A CPU backend consumes USIR and a
graphics backend consumes shader and resource operations through its own
submission interface. Host-specific code selects executable-memory,
presentation and device I/O adapters.

| Profile | Executable boundary | Further requirements |
|---|---|---|
| Application Mode | PE32 reference runtime and a freestanding AMD64 PE32+/ELF64 runner. The AMD64 runner translates dword and qword MOV. ELF64 maps independent R, RX and RW segments, including zero-filled BSS, through Skrillex Machine. | Guest calling convention, dynamic loading, OS ABI adaptation and threads. |
| System Mode | A flat AMD64 guest sets up a modern VirtIO-MMIO split ring and reads a block sector. A four-level AMD64 page-table probe checks translations and page-fault bits over Machine RAM. | x86 reset and privilege state, paged instruction execution with A/D updates and TLB, exception delivery, interrupt controllers, clocks, PCI and firmware boot. |
| Installation Mode | Deterministic AMD64 entry-block compilation writes a versioned artifact with exact guest bytes and AArch64 code. Verification recompiles with the current backend and compares the entire artifact. | A whole-program inventory, relocations, a persistently reusable trust boundary, semantic deduplication and AOT/JIT handoff for dynamic blocks. |

## Address map and device execution

RAM regions declare read, write and execute rights. A nonempty access must fit
entirely in one region. MMIO callbacks receive offsets within their own
region. The address map uses full-width physical addresses and detects range
overflow before exposing a pointer or invoking a callback. Callers provide RAM
storage and serialize access. A future MMU supplies physical translations
before the bus call. The current AMD64 application profile uses a flat guest
address map.

An AMD64 data block contains one dword or qword MOV. The runtime validates
permissions, rejects spans outside the AMD64 48-bit canonical ranges and
stages the whole RAM operand. A successful store publishes
the whole operand and invalidates overlapping addresses in the native block
cache. A failed access preserves the destination and points to the faulting
instruction. The application path accepts RAM spans. The flat Machine I/O
profile accepts synchronous MMIO explicitly. It performs device accesses
through checked bus callbacks and conservatively clears cached native blocks
after a successful callback, since the device can write through DMA.

The page-table probe reads guest RAM without modifying it. It checks 48-bit
canonical addresses, 4 KiB and 2 MiB pages, feature-gated 1 GiB pages, U/S,
R/W, NX and CR0.WP. A probe reports page-fault bits and the faulting linear
address. The caller still owns translation side effects and exception
delivery. [Intel SDM, volume 3A](https://www.intel.com/content/www/us/en/content-details/874249/intel-64-and-ia-32-architectures-software-developer-s-manual-volume-3a-system-programming-guide-part-1.html).

The split-ring implementation validates descriptor chains and checked RAM
permissions before dispatching a device handler. It handles 16-bit index
rollover and can report an interrupt request after publishing a used record.
The read-only block backend implements `VIRTIO_BLK_T_IN`. VirtIO-MMIO v2
negotiates `VERSION_1` and `RO`, handles 64-bit queue addresses, gates queue
service on `DRIVER_OK` and exposes the interrupt level and acknowledgment.
The test guest builds its own descriptors and queue in RAM above 4 GiB,
reads a 512-byte sector, and acknowledges the used-buffer interrupt.
The integration test also runs with AArch64-generated CPU blocks under QEMU.
The transport provides a virtual IRQ line. Delivery through a guest interrupt
controller and concurrent DMA remain separate work. [OASIS VirtIO 1.3](https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html).

## Offline entry compilation

```sh
make host x64-fixtures
build/skrillex --prepare-x64 build/SkrillexX64-test.exe entry.skraot
build/skrillex --verify-x64-aot build/SkrillexX64-test.elf entry.skraot
```

The two fixture containers share the same entry address and first block.
The artifact binds the version and ABI, guest address, exact decoded
source, instruction count and emitted bytes. The CLI creates a new file.
Verification compares it with a fresh lift, optimization and emission. The
runtime currently executes freshly emitted blocks from its in-memory JIT
cache. This gate establishes reproducibility of the saved block. Trusted
reuse and measured installation-time benefit remain unverified.

The existing offline learned bitwise pass proposes transformations. Its
independent truth-table proof prevents unverified proposals from becoming
optimization rules. USIR, architectural effects and device protocols retain
deterministic semantics.

## Platform and dependency choices

Use an x86/AMD64 compatibility profile whose CPU features can be enabled
from verified ISA evidence. Silvermont/Airmont gives a baseline for test
selection. Cortex-A57 and Tegra X1 GM20B define the first measured target.
GeForce 830M is a Maxwell-era compatibility reference. VirtIO device profiles
express interfaces and capabilities. An independent
guest driver can use those interfaces while the host selects its own hardware
oriented backend. GPU performance should come from the available host GPU
and measured pipelines.

| Component | Role and portability |
|---|---|
| deko3d and UAM | Keep the existing Switch-specific submission and offline Maxwell compilation adapters. The three Switch smoke applications cover dispatch, readback and triangle presentation. [deko3d](https://github.com/devkitPro/deko3d) · [UAM](https://github.com/devkitPro/uam). |
| Linux DRM/KMS, Mesa and Nouveau/NVK | Linux is an independent host target for GPU submission and presentation. NVK uses the Linux kernel interface. Its documented NVIDIA generation range alone gives no execution evidence for this Switch software stack. Review any shader compiler extraction independently of the kernel driver. [DRM/KMS](https://docs.kernel.org/gpu/drm-kms.html) · [NVK](https://docs.mesa3d.org/drivers/nvk.html). |
| envytools | Use public register and instruction documentation for Maxwell investigations and comparison with emitted code. Review per-file licensing before importing implementation or generated tables. [envytools](https://envytools.readthedocs.io/en/latest/). |
| VirtIO-GPU, VirGL and Venus | Keep the guest protocol above host drivers. VirGL targets a host OpenGL renderer. Venus transports Vulkan through a host renderer with platform prerequisites. Each path needs a real queue-to-renderer round trip with compatibility tests. [VirtIO GPU specification](https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html) · [VirGL](https://docs.mesa3d.org/drivers/virgl.html) · [Venus](https://docs.mesa3d.org/drivers/venus.html). |
| QEMU, OVMF and SeaBIOS | Use QEMU as an external system reference. Select a pinned firmware and reproducible guest image once reset, MMU, interrupt and bus prerequisites exist. QEMU has GPLv2 licensing, so inspect exact file terms before incorporating code. [QEMU system emulation](https://www.qemu.org/docs/master/system/introduction.html) · [QEMU license](https://www.qemu.org/docs/master/about/license.html) · [OVMF](https://github.com/tianocore/edk2/tree/master/OvmfPkg) · [SeaBIOS](https://www.seabios.org/). |

These are component candidates and architecture references. Current builds
retain their existing verified dependencies and accompanying notices.
