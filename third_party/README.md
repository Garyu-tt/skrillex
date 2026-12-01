# Third-party licenses and notices

The [project LICENSE](../LICENSE) applies to original Skrillex code. The upstream terms and copyright notices below continue to apply to third-party material. Git history records project contributions.

| Component | Role and terms | Source and notices |
|---|---|---|
| Intel XED | The host importer reads pinned Apache-2.0 encoding data. The repository ships a summary and a support overlay. Apache-2.0 code can be combined with GPLv3 code with the Apache notices preserved. | [Pinned XED notice](intel-xed.md), [verbatim license](intel-xed.LICENSE.txt) |
| Khronos SPIRV-Headers | The host importer reads the pinned MIT-licensed core grammar. The repository ships a summary and a support overlay. Preserve the grammar's copyright and permission notice when conveying substantial portions. | [Pinned Khronos notice](spirv-headers.md), [verbatim license inventory](spirv-headers.LICENSE.txt) |
| libnx | The Switch build links the ISC-licensed libnx runtime. ISC is GPL-compatible. The installed version checked for this build is 4.12.0. Preserve the libnx copyright and permission notice when conveying copies. | [libnx v4.12.0 upstream notice](https://github.com/switchbrew/libnx/blob/v4.12.0/LICENSE.md), [verbatim local copy](libnx-4.12.0.LICENSE.txt) |
| devkitA64 GCC and Newlib | Build tools and target runtime archives come from devkitPro. GCC runtime components carry the applicable GCC Runtime Library Exception where designated by their source. Newlib is a collection of components with per-file terms. Keep the toolchain versions and corresponding notices with release records. | [GCC runtime exception](https://gcc.gnu.org/onlinedocs/libstdc++/manual/license.html), [devkitPro Newlib notices](https://github.com/devkitPro/newlib/blob/master/COPYING.NEWLIB) |
| GitHub Actions, host C and Python toolchains, QEMU | External build or test tools. The repository does not bundle these tools. | [GitHub Actions](https://github.com/actions), [QEMU license](https://www.qemu.org/docs/master/about/license.html) |

## Candidates for future integration

deko3d uses the Zlib license. UAM has Zlib terms for its own code and different notices for imported Mesa material. Mesa and Nouveau are mostly MIT, with component and file exceptions. Review the selected revision, exact files, transitive runtime dependencies and generated artifacts before copying any part of these projects. LLVM, Ghidra and Remill are research candidates and are not linked by the current runtime. [deko3d license](https://github.com/devkitPro/deko3d/blob/master/LICENSE), [UAM license](https://github.com/devkitPro/uam/blob/master/LICENSE), [Mesa license inventory](https://docs.mesa3d.org/license.html).

For imports, record the upstream URL, exact revision and SPDX expression. Keep applicable copyright, license and NOTICE files verbatim and mark modifications where required. An incompatible or unverified component stays out of the combined source and binary. The GNU compatibility guidance documents combinations with GPLv3, including Apache-2.0, ISC, Expat/MIT and Zlib. [GNU license compatibility list](https://www.gnu.org/licenses/license-list.html).
