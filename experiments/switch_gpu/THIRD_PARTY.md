<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Third-party tools and libraries

The source in this directory is entirely original GPL-3.0-or-later project code.
It does not copy libnx, deko3d, UAM, or switch-examples implementation source.
The build links to installed libraries and uses installed tools supplied by
devkitPro. This file records names, links, license categories, and documentation
consulted; it does not reproduce third-party license text.

- [libnx](https://github.com/switchbrew/libnx) provides the Horizon homebrew
  runtime, window, input, and RomFS APIs. Upstream license: ISC; see upstream
  `LICENSE.md`.
- [deko3d](https://github.com/devkitPro/deko3d) provides the public low-level GPU
  API and debug library. Upstream license: zlib; see upstream `LICENSE`.
- [UAM](https://github.com/devkitPro/uam) is the offline build-host shader
  compiler that produces DKSH files. Its own repository contains the governing
  license and notices for the Mesa/nouveau-derived compiler components.
- [switch-examples](https://github.com/switchbrew/switch-examples) and the
  [deko3d Primer](https://github.com/devkitPro/deko3d/blob/master/Primer.md) were
  consulted as public API documentation. No example source is redistributed in
  this directory.

These dependencies remain under their respective upstream licenses. Generated
DKSH files and the linked NRO are build artifacts and are not checked in here.
