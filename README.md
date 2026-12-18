[**English**](README.md) · [Русский](README.ru.md) · [Українська](README.uk.md)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/brand/skrillex-banner-dark.svg">
  <source media="(prefers-color-scheme: light)" srcset="docs/assets/brand/skrillex-banner-light.svg">
  <img alt="Skrillex — x86-64 to ARM64 binary translation" src="docs/assets/brand/skrillex-banner-light.svg" width="100%">
</picture>

[![Stage: experimental](https://img.shields.io/badge/stage-experimental-66519A?style=flat-square)](docs/public/STATUS.md)
[![Target: x86-64 → ARM64](https://img.shields.io/badge/x86--64-%E2%86%92_ARM64-236B60?style=flat-square)](docs/x64.md)
[![License: see notices](https://img.shields.io/badge/license-see_notices-485E76?style=flat-square)](docs/public/THIRD_PARTY_NOTICES.md)

**A small, inspectable translation core for running machine code across architectures.**

I started Skrillex to explore how directly an existing program—and eventually an
entire operating system—can run on a different CPU. My aim is a thin translator
with explicit machine semantics and reusable native backends. Every additional
layer should justify its cost. — **Mirbi (Garyu-tt)**

[Status & evidence](docs/public/STATUS.md) · [Build & run](#build-and-run) ·
[Architecture](#architecture) · [Roadmap](docs/public/ROADMAP.md) ·
[Documentation](docs/README.md) · [Exoboot](https://github.com/Garyu-tt/exoboot)

## Where the project stands

The x86-64 → ARM64 foundation is implemented. A diagnostic x86-64 Linux guest
has reached `/init` and an interactive shell on a physical Nintendo Switch Lite.
Standard distribution compatibility and a complete graphics session remain active
engineering work. The evidence comes from different revisions:

| Scope | Recorded result | Source |
| --- | --- | --- |
| Default branch | Bounded AMD64/IA-32 translation, AArch64 emission, reference execution, machine model and tests. | [Core](docs/usir.md), [AMD64](docs/x64.md), [Machine](docs/machine.md) |
| Physical P0, sample S27 | Diagnostic Linux `/init`, shell, `uname -m = x86_64`, and a fresh command response in the device framebuffer. | [Skrillex #1668](https://github.com/Garyu-tt/skrillex/pull/1668), [physical report](https://github.com/Garyu-tt/exoboot/blob/711f21f972383b73df945f0c9f72648e64b15332/docs/P0-PHYSICAL-LINUX-20261217.md) |
| P1 integration drafts | Standard VirtIO devices, native host services and further CPU coverage. Physical S31 reached `/init`; the original glibc rejected the incomplete CPU baseline and the guest panicked. | [#1696](https://github.com/Garyu-tt/skrillex/pull/1696), [#1704](https://github.com/Garyu-tt/skrillex/pull/1704) |
| Next acceptance | Unchanged distribution userspace, then KDE Plasma and verified guest GPU acceleration. | [Roadmap](docs/public/ROADMAP.md) |

This is a research and development project. P0/P1 results are published on
integration branches; they are not a claim that the default branch boots an
arbitrary Linux image. The [status ledger](docs/public/STATUS.md) pins the
revisions, observations and remaining gaps. Snapshot: **18 December 2026**.

## The design I am pursuing

**Translate the CPU contract; keep the guest intact.** The target is an original
distribution kernel and normal packages, including libc, systemd, KDE and Mesa.
An unsupported instruction or device behavior belongs in the translator or its
platform backend. Changing a guest package to hide that defect would make the
result harder to reproduce and maintain.

**Keep the translation core small.** Skrillex uses an internal semantic
representation, USIR, to express registers, flags, memory and control flow.
That representation makes translation and verification inspectable. It is not
an additional guest operating system. The current hardware experiment does use
an ARM64 Linux RAM host for device services; reducing platform overhead is a
direction to measure, not a result already achieved.

**Reuse working platform components.** The system experiments expose standard
virtual devices to the guest and connect them to native host services. CPU
translation, the machine model, presentation and input have separate contracts.
The [P1 integration](https://github.com/Garyu-tt/skrillex/pull/1696) keeps these
boundaries explicit.

## Development philosophy

I develop Skrillex with active use of large language models and autonomous AI
agents. This is a deliberate engineering method. I define the concept,
architectural direction, requirements and acceptance criteria; agents contribute
implementation, research, optimization, debugging and testing within that direction.
Several independent agents work on separate tasks and review each other's results.

The work advances through experiments, automated tests and trials on physical
hardware. I invest substantial personal funds, computing resources and time in
that process. Generated code is examined through the same concrete questions as
any other change: does it preserve instruction semantics, handle faults correctly,
and produce the recorded result on the stated target?

For me, quality means reproducible evidence, correct behavior and a working
system. The method used to write the source does not establish those properties;
verification does. I want the development process to remain transparent, with
human decisions, agent contributions and upstream authorship recorded separately.
[Credits](docs/public/CREDITS.md) and [the status ledger](docs/public/STATUS.md)
make that distinction visible.

## Architecture

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/brand/skrillex-architecture-dark.svg">
  <source media="(prefers-color-scheme: light)" srcset="docs/assets/brand/skrillex-architecture-light.svg">
  <img alt="Skrillex translation core, reference executor and machine services" src="docs/assets/brand/skrillex-architecture-light.svg" width="100%">
</picture>

Dynamic binary translation works on bounded blocks of guest instructions.
The frontend decodes and lifts their effects into USIR. The hosted native path
can fold constants and remove unused values, emit AArch64 code, and reuse a
validated translation. A portable reference executor provides another way to
execute the same supported semantics and compare results.

| Responsibility | Implementation |
| --- | --- |
| AMD64 and IA-32 instruction lifting | [`x64_lift.c`](source/x64_lift.c), [`x86_lift.c`](source/x86_lift.c) |
| Typed SSA, explicit effects and reference execution | [`usir.c`](source/usir.c), [`usir.h`](include/skrillex/usir.h) |
| Conservative optimization and native emission | [`usir_opt.c`](source/usir_opt.c), [`aarch64_emit.c`](source/aarch64_emit.c) |
| Executable memory and bounded translation cache | [`native_code.c`](source/native_code.c), [`block_cache.c`](source/block_cache.c) |
| Guest dispatch, state and execution budgets | [`x64_run.c`](source/x64_run.c) |
| RAM/MMIO, paging, interrupts and system calls | [`machine.c`](source/machine.c), [`x64_mmu.c`](source/x64_mmu.c), [Machine reference](docs/machine.md) |
| PE32+/ELF64 loading and Linux boot parameters | [`pe64_image.c`](source/pe64_image.c), [`elf64_image.c`](source/elf64_image.c), [`linux_bzimage.c`](source/linux_bzimage.c) |
| Exoboot interoperability | [`exoboot_handoff.c`](source/exoboot_handoff.c), [handoff license scope](docs/exoboot-handoff-license.md) |

Cache keys include architecture, mode, guest PC and the exact instruction bytes.
Memory accesses carry permission and boundary checks; the system profile models
guest paging, interrupts, privilege transitions and SYSCALL/SYSRETQ. These are
implemented subsets with focused tests, not complete x86 compatibility.

There is also a bounded freestanding AArch64 execution backend. Its heapless
one-shot profile deliberately disables caching and the owning optimizer passes.
It requires a platform-supplied executable arena. See [the precise
contract](docs/x64.md#heapless-one-shot-native-profile).

### From instructions to native execution

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/brand/translation-dark.svg">
  <source media="(prefers-color-scheme: light)" srcset="docs/assets/brand/translation-light.svg">
  <img alt="Conceptual instruction translation through explicit semantic effects" src="docs/assets/brand/translation-light.svg" width="100%">
</picture>

The illustration explains the transformation; it is not a disassembly capture
or a promise of one host instruction per guest instruction. Registers, flags,
fault behavior and memory side effects all have to survive translation.
[USIR](docs/usir.md) and [AMD64 execution](docs/x64.md) document those boundaries.

## Why build a separate translator?

I want to investigate a runtime whose CPU semantics, memory ownership and
platform dependencies can be reviewed together, including constrained and
freestanding execution. That is a different engineering scope from simply
launching an existing desktop application. It also gives the project a place
to test optimizations against a reference executor before trusting them.

| Project / approach | Relevant distinction |
| --- | --- |
| [QEMU / TCG](https://www.qemu.org/docs/master/about/index.html) | Provides both system and user-mode emulation across many targets. Skrillex has a much narrower experimental implementation and uses QEMU in its own AArch64 tests. |
| [Box64](https://github.com/ptitSeb/box64) | Targets Linux userspace and can use native host libraries. Skrillex's system profile also models a guest kernel and virtual devices. |
| [FEX](https://fex-emu.com/) | Runs x86/x86-64 applications on ARM64 Linux. Skrillex's present focus includes full guest-kernel execution and Exoboot integration. |

These projects are valuable references. This repository does not establish a
performance or compatibility advantage over them. The original PE32/Win32 and
CPU-rendered D3D9 experiments remain in the source as bounded reference work;
they do not imply Windows or game compatibility. [Historical scope](docs/architecture.md).

## Nintendo Switch: the physical experiment

The accepted S27 path was **Exoboot slot A → L4T ARM64 RAM host → AArch64
Skrillex runtime → diagnostic x86-64 Linux**. It used the separately built
`6.12.117-skrillex-p0` kernel and a reproducible musl BusyBox initramfs.
The guest executed `/init`, answered a fresh shell challenge and returned to
its prompt. [Exact inputs and acceptance](https://github.com/Garyu-tt/exoboot/blob/711f21f972383b73df945f0c9f72648e64b15332/docs/P0-PHYSICAL-SHELL-20261218-HANDOFF.md).

![Actual S27 guest shell framebuffer on Nintendo Switch Lite](docs/assets/screenshots/switch-linux-s27.png)

*Recorded `/dev/fb0` pixels, decoded and rotated. The guest UART is mirrored to
the ARM64 host console; this is neither guest graphics-driver output nor an
optical photograph. The [independent acceptance review](https://github.com/Garyu-tt/exoboot/blob/711f21f972383b73df945f0c9f72648e64b15332/docs/evidence/p0-physical-linux-20261217/first-physical/sample27-final-independent-review.json)
binds the run, guest response and pixels. S27 was a bounded diagnostic run.*

P1 is advancing the unchanged Ubuntu path. Standard VirtIO-net, input and GPU
endpoints and native backends have component evidence on draft branches. Native
VirGL transport tests on Switch are useful progress; they do not prove that the
guest's DRM/Mesa stack or KDE session works. The recovered S30 log also records
the original Ubuntu `virtio_gpu` driver loading, with an explicit `driver-load-only`
result. The [continuation report](https://github.com/Garyu-tt/skrillex/blob/b3a033fa20ade974e2ad7276a0cd155670b989cc/docs/P1-CONTINUATION-20261218.md)
and [#1704](https://github.com/Garyu-tt/skrillex/pull/1704) preserve that result,
the current CPU baseline and the failed stock-guest attempts.

## Exoboot and the wider system

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/brand/ecosystem-dark.svg">
  <source media="(prefers-color-scheme: light)" srcset="docs/assets/brand/ecosystem-light.svg">
  <img alt="Exoboot, Skrillex, the guest OS and native platform services" src="docs/assets/brand/ecosystem-light.svg" width="100%">
</picture>

[Exoboot](https://github.com/Garyu-tt/exoboot) supplies the boot and recovery side
of the ecosystem. Skrillex supplies CPU translation and the guest machine model.
The physical path retains the known-working slot and rollback route. Companion,
Zephyr and ExoUI belong to the surrounding control and interface work; they are
not dependencies of every translator build.

**Exodus** is my long-term direction for turning these parts into a coherent
cross-architecture environment. It is a project direction, not a released
operating system or a completed compatibility layer. The next concrete target
is an unchanged x86-64 distribution running KDE Plasma with measured, verified
hardware acceleration. [Acceptance sequence](docs/public/ROADMAP.md).

## Build and run

Start with public synthetic fixtures on Linux. Requirements: a C11 compiler,
GNU Make and Python 3. No guest OS image or proprietary application is needed.

```sh
git clone https://github.com/Garyu-tt/skrillex.git
cd skrillex
make host x64-fixtures
build/skrillex --x64 build/SkrillexX64-test.exe
build/skrillex --x64 build/SkrillexX64-test.elf
make check-x64-cli
```

The two small fixtures return `RAX=0100000000000005`. On AArch64 Linux, use
`build/skrillex --translate-x64 build/SkrillexX64-test.elf` for native execution.
On an x86-64 host, `make check-aarch64` needs an AArch64 cross-compiler and
`qemu-aarch64`. The full host suites are `make check check-isa check-shader
check-superopt`; shader tools have their own [instructions](docs/spirv-compute.md).

`make switch` is the separate devkitA64/libnx homebrew target. It builds
`build/Skrillex-Universal.nro`; it is not the physical P0/P1 Linux boot bundle.
Read [AMD64 usage](docs/x64.md), [the physical handoff](https://github.com/Garyu-tt/exoboot/blob/711f21f972383b73df945f0c9f72648e64b15332/docs/P0-PHYSICAL-SHELL-20261218-HANDOFF.md)
and the exact branch documentation before trying hardware experiments.

[Releases](https://github.com/Garyu-tt/skrillex/releases) ·
[Build workflows](https://github.com/Garyu-tt/skrillex/actions) ·
[Issues](https://github.com/Garyu-tt/skrillex/issues) ·
[Open pull requests](https://github.com/Garyu-tt/skrillex/pulls)

## Contributing

Useful contributions include instruction semantics with native CPU oracles,
precise memory/fault tests, standard-device contracts, reproducible hardware
evidence and documentation corrections. Read the relevant open PR before
starting: much of P1 is a stacked integration effort.

Include the source revision, build command, target and actual result with a
test report. A successful host build, an AArch64/QEMU test and a physical Switch
run establish different facts. [Evidence ledger](docs/public/STATUS.md).

## Credits, acknowledgements and licenses

**Mirbi (Garyu-tt)** founded the project and defines its concept and architectural
direction. [Credits](docs/public/CREDITS.md) records confirmed implementation and
research contributions, including AI-assisted work, and the attribution boundary
for **Никс (Nix)**.

The work relies on open specifications, tools and research from the Linux,
Switch homebrew, compiler and emulation communities. Intel XED, Khronos,
switchbrew/libnx, devkitPro/deko3d/UAM and their contributors retain their
authorship; P1 also documents its upstream arithmetic and native-service sources.

The repository retains [GPLv3](LICENSE), [GPLv2](LICENSES/GPL-2.0.txt), scoped
grants and per-file terms. It has no blanket GPLv2 compatibility declaration.
Read [Third-party notices](docs/public/THIRD_PARTY_NOTICES.md) and the existing
[license inventory](third_party/README.md) before redistributing a combined build.

[Ecosystem catalog](https://github.com/Garyu-tt/Garyu-tt) · [ExoUI](https://github.com/Garyu-tt/ExoUI) · [EmergMesh](https://github.com/Garyu-tt/EmergMesh) · [Noosphere](https://github.com/Garyu-tt/noosphere-lite-mcp)
