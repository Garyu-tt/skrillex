# Third-party licenses and notices

The [project LICENSE](../LICENSE) applies to original Skrillex code. The upstream terms and copyright notices below continue to apply to third-party material. Git history records project contributions.

| Component | Role and terms | Source and notices |
|---|---|---|
| Intel XED | The host importer reads pinned Apache-2.0 encoding data. The repository ships a summary and a support overlay. Apache-2.0 code can be combined with GPLv3 code with the Apache notices preserved. | [Pinned XED notice](intel-xed.md), [verbatim license](intel-xed.LICENSE.txt) |
| Khronos SPIRV-Headers | The host importer reads the pinned MIT-licensed core grammar. The repository ships a summary and a support overlay. Preserve the grammar's copyright and permission notice when conveying substantial portions. | [Pinned Khronos notice](spirv-headers.md), [verbatim license inventory](spirv-headers.LICENSE.txt) |
| libnx | The Switch build links the ISC-licensed libnx runtime. ISC is GPL-compatible. The installed version checked for this build is 4.12.0. Preserve the libnx copyright and permission notice when conveying copies. | [libnx v4.12.0 upstream notice](https://github.com/switchbrew/libnx/blob/v4.12.0/LICENSE.md), [verbatim local copy](libnx-4.12.0.LICENSE.txt) |
| deko3d | The independent Switch GPU sample links deko3d 0.5.0 under the GPL-compatible Zlib license. Preserve its attribution and notice. | [deko3d v0.5.0 upstream notice](https://github.com/devkitPro/deko3d/blob/v0.5.0/LICENSE), [verbatim local copy](deko3d-0.5.0.LICENSE.txt) |
| UAM | External host shader compiler for the GPU sample. The build compiles hand-written GLSL and GLSL lowered from Skrillex's SPIR-V fixture into DKSH modules. UAM 1.1.0 applies Zlib to its original files and separate notices to imported Mesa material. | [UAM upstream license inventory](https://github.com/devkitPro/uam/blob/v1.1.0/LICENSE), [verbatim local copy](uam-1.1.0.LICENSE.txt) |
| devkitA64 GCC and Newlib | Build tools and target runtime archives come from devkitPro. For the verified r30 build, GCC 16.1 uses the GCC Runtime Library Exception where designated by its source. Newlib 4.6.0.20260123 is a collection of components with per-file terms. | [devkitA64 package recipe](https://github.com/devkitPro/pacman-packages/commit/f103fe8), [Newlib upstream release](https://sourceware.org/pub/newlib/), [GCC runtime exception](gcc-16.1-runtime.LICENSE.txt), [Newlib notices](newlib-4.6.0.20260123.LICENSE.txt) |
| GitHub Actions, host C and Python toolchains, QEMU, SPIRV-Tools | External build or test tools. The repository does not bundle these tools. SPIRV-Tools is Apache-2.0. | [GitHub Actions](https://github.com/actions), [QEMU license](https://www.qemu.org/docs/master/about/license.html), [SPIRV-Tools license](https://github.com/KhronosGroup/SPIRV-Tools/blob/main/LICENSE) |

## Candidates for future integration

Mesa and Nouveau are mostly MIT, with component and file exceptions. Review the selected revision, exact files, transitive runtime dependencies and generated artifacts before importing these projects. LLVM, Ghidra and Remill are research candidates for later integration. [Mesa license inventory](https://docs.mesa3d.org/license.html).

For imports, record the upstream URL, exact revision and SPDX expression. Keep applicable copyright, license and NOTICE files verbatim and mark modifications where required. An incompatible or unverified component stays out of the combined source and binary. The GNU compatibility guidance documents combinations with GPLv3, including Apache-2.0, ISC, Expat/MIT and Zlib. [GNU license compatibility list](https://www.gnu.org/licenses/license-list.html).
