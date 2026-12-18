# Stock Ubuntu graphics readiness — 2026-12-18

The original 3 GiB rootfs
`32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202`
contains the standard guest virtio-gpu / Mesa VirGL / Plasma Wayland stack.
The read-only audit found no missing required component in the selected stack.
It did not mount or change the image, touch a live mutable disk or execute a
guest program.

- Mesa `25.2.8-0ubuntu0.24.04.5` contains the virtio_gpu DRI entrypoint and
  Gallium VirGL code; EGL/GLVND, GBM and Qt Wayland plugins are present.
- KWin `4:5.27.11-0ubuntu3` includes its DRM backend in `libkwin`. The configured
  SDDM autologin selects the existing Plasma Wayland session and installed
  `startplasma-wayland`; the KWin unit uses the installed Xwayland.
- The matching kernel module directory contains `virtio-gpu.ko.zst`, its
  `virtio_dma_buf` dependency and `virtio_input.ko.zst`, with device aliases.
- 236 selected ELF objects have a closed dependency set. The installed package
  dependency check covers 802 packages and 4,580 mandatory dependency groups;
  no missing or unsatisfied entry was found. 45 checked files match the image's
  installed dpkg MD5 metadata.
- The image SHA-256 and inode/size/time identity remained unchanged in all three
  full before/after hash phases.

There is no evidence here of a successful KWin session, guest frame or physical
hardware acceleration. Those remain the responsibility of the continuing full
guest run. The file set does not currently justify replacing Mesa, KWin or guest
drivers, or adding packages speculatively.

The [detailed report and exact receipts](evidence/p1-stock-graphics-readiness-20261218/README.md)
describe the session path, module metadata, scope limits and a corrected audit
parser error. The first parser failure is preserved and is not a guest defect.
