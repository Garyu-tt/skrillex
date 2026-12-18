# ARM64 runner with an explicit finite cold-boot budget

This package builds exactly `21b728b47f07727f33c2a799ab14de048d9faad5`, tree
`4e3317f5917c90839a5a02aed7ae626ab86c053e`. It contains the reviewed explicit
`--extended-boot-budget` policy and no new presenter code. The original default
3.2-billion retirement / 440,000-call limits and accepted S27 artifacts remain
unchanged. The explicit mode permits at most 8 billion retirements and 1.1
million calls, retaining the 8,192-instruction slice and checked accounting.

[independent-review.json](independent-review.json) records the source review of
all seven files. The [build recipe](build.py) compiles the original accounting
test for AArch64 and executes it through `qemu-aarch64 -cpu cortex-a57` before
building the runner. That test passed, including crossing the 32-bit boundary
and refusal to exceed the selected 64-bit retirement budget.

The compiled native runner then passed private-loader startup, the existing
synthetic x86 serial `cI` / HLT control, and three explicit 8B / 1.1M option
order controls. Five negative controls reject the larger budget without its
flag, values above either new ceiling, duplicate flags, and uint64 overflow;
they return usage status 2 without guest output. This executes the new parser
and bounded native control path, not billions of instructions or a Linux boot.

The prior native XORPS qualification is copied unchanged as
[xorps-native-reused.json](xorps-native-reused.json). All four CPU source/test
hashes still match that qualification, so the unchanged CPU matrix is not run
again. Every raw stdout/stderr hash in [out/MANIFEST.json](out/MANIFEST.json)
was checked again after export. Empty streams, ELF whitespace and compiler
output's final blank line remain byte-exact.

| Artifact | Bytes | SHA-256 |
| --- | ---: | --- |
| ARM64 addon archive | 145,738 | `6e80f02e2a3a5eb7b14f1a8c2017205da5bf51fe4706bc6bfa9184a5de0d2043` |
| Runner | 295,496 | `b4c0019d1474796dc023d1e02e04133e137844e6600e1473d849d3ea0ea20b93` |
| Source delta bundle | 4,557 | `377b00dd83c4e43a08991cc2798ec5fb7ea18998217b8ca9a3aad9a002ef3047` |
| Runtime manifest | See receipt | `9bcaf30baed984837ba559ec8f113d027495a86a3d1346ca415379a386bfff14` |

The laptop archive is retained at
`C:\Users\mIrbI\Documents\Exoboot-Skrillex-Continuation\cab492c50379\p0\p1-gpu-runner-20261218-v4\gpu-runner-arm64-addon.tar.gz`.
[bundle-receipt.json](bundle-receipt.json) records its exact identity. The
qualified private EGL/VirGL closure and launcher are reused; the v3 package
is retained independently. No host GPU was opened by these controls, and this
packet makes no physical, original-kernel boot, guest-rendering or presentation
acceptance claim. Those require the separate physical run and its raw logs.
