# GET_CAPSET during the G04 Xorg attempt

The physical run ended at the separate MOVLPS store in Mesa. Linux logged
a 0x1205 response to command 0x109 (GET_CAPSET). G04 advertised ID 1,
maximum version 1, 308 bytes and ID 2, maximum version 2, 1408 bytes.
The terminal record has one rejection and zero backend failures. It does
not include the request fields. The following defect is reproducible
without assuming which rejection actually occurred on the device.

## Client and provider agreement

* Original Ubuntu libgallium SHA-256
  `74a08df4f8e63b67f7500e996072a0d8f6c16359d0c04b10de765f8c6acb87dc`,
  call at +0xc1a08d, routine +0xc2a670. The GETPARAM result for key 2
  selects VIRGL or VIRGL2. At +0xc2a75c and +0xc2a774 the first 16 bytes
  of GET_CAPS are cleared. ID and pointer stores leave version at +4
  zero for the ioctl at +0xc2a7a7. The ID 1 retry also preserves zero.
* virglrenderer 1.3.0 commit `ca50e008863837e094747a69974dde3ae148aeaa`,
  archive SHA-256 `a52334a12e2994c88f4a693e0ab6c334ffc054e11da308be2c5bd3a2c30eb21f`,
  packaged AArch64 library SHA-256
  `d57b1bf7a269839b196b40ee97b960be77ff1e0ef29db48a84f1e8bcbbfe6e00`.
  src/virglrenderer.c lines 178–185 forward the requested version.
  src/vrend/vrend_renderer.c lines 81–91, 12863–12914 and 13133–13150
  accept versions 0/1 for VIRGL and 0/1/2 for VIRGL2.
* The G04 endpoint and the VirGL adapter each refused version zero.
  Both now pass it through only for the two advertised legacy IDs.
  Unadvertised IDs, versions above maximum, undersized replies and
  invalid provider sizes remain errors.

## Offline validation

The endpoint and adapter checks with the pinned provider's version and
layout logic reproduced 0x1205 before this change and returned 0x1103
afterwards with 332 and 1432 bytes including the 24-byte header.
The checks used markers for GL-dependent capability content. Negative
controls included a one-byte shortage, an unknown ID and a version
above maximum. The in-tree virtio-gpu regression covers both legacy
IDs and the boundaries. AMD64 and QEMU AArch64 passed, including the
separate SG quota regressions with small and default limits. Native
sanitizer tests passed. No guest 3D or physical G05 result is implied.
