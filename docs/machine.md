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
| Application Mode | PE32 reference runtime and a freestanding AMD64 PE32+/ELF64 runner. The AMD64 runner maps executable bytes RX and a guest stack RW through Skrillex Machine. It translates selected qword loads and stores, including RIP-relative and stack-relative addresses. | Guest calling convention, general executable segments, dynamic loading, OS ABI adaptation and threads. |
| System Mode | Portable physical RAM/MMIO and a tested direct split virtqueue with a read-only VirtIO block request handler. The device reads 512-byte sectors from a caller-owned image. | x86 reset and privilege state, page tables and fault delivery, interrupts, clocks, PCI or VirtIO-MMIO, feature negotiation and firmware boot. |
| Installation Mode | Deterministic AMD64 entry-block compilation writes a versioned artifact with exact guest bytes and AArch64 code. Verification recompiles with the current backend and compares the entire artifact. | A whole-program inventory, relocations, a persistently reusable trust boundary, semantic deduplication and AOT/JIT handoff for dynamic blocks. |

## Address map and device execution

RAM regions declare read, write and execute rights. A nonempty access must fit
entirely in one region. MMIO callbacks receive offsets within their own
region. The address map uses full-width physical addresses and detects range
overflow before exposing a pointer or invoking a callback. Callers provide RAM
storage and serialize access. A future MMU supplies physical translations
before the bus call. The current AMD64 application profile uses a flat guest
address map.

An AMD64 data block contains one qword MOV. The runtime validates permissions
and stages the whole operand. A successful store publishes all eight bytes
and invalidates overlapping addresses in the native block cache. A failed
access preserves the destination and points to the faulting instruction.
The current CPU path accepts RAM spans for these accesses. MMIO dispatch is
available to an explicit bus caller.

The split-ring implementation validates descriptor chains and checked RAM
permissions before dispatching a device handler. It handles 16-bit index
rollover and can report an interrupt request after publishing a used record.
The read-only block backend implements `VIRTIO_BLK_T_IN` and returns status
for rejected requests. The current queue uses serial access, direct
descriptors and ordinary split rings. Transport, async DMA, interrupt delivery,
and other device types remain separate work. [OASIS VirtIO 1.3](https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html).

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
