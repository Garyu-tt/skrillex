# ARM64 runner with the observed XORPS translation fix

Both native SIMD regression targets passed under `qemu-aarch64 -cpu cortex-a57`
before the optional GPU runner was compiled. The normal target exercises both
USIR and generated AArch64 code; the default-profile target confirms that the
diagnostic SSE profile remains opt-in. The test output's historical S15–S26
names identify fixtures, not a new physical run.

CPU source `8fb6a41363092ca54adc783cc83ede4307f07125` was cherry-picked without
changes as `790ff4938571f2befafb3424059a5637decc2fb0`, tree
`c21137c3354657e94ce6ffad5981663f8b3d7de6`. Every one of its four source/test files
was compared by SHA-256 with that original CPU commit after the ARM build.
The source bundle is 22,919 bytes, SHA-256
`4b977bc6b53a2c2d848630a3306b54c01027d8d9c38e2036e1771a5325d8889f`.

The [build recipe](build.py), [native qualification](xorps-native.json),
raw `compile-simd` and `native-x64-system-sse-move` logs record exact commands,
compiler identity, source hashes and executable hashes. The native receipt is
4,077 bytes, SHA-256
`850000f31df8d31cd81d39a87c9496cbec34ea36850c4f661c9d402db4bf9115`.

The optional ARM64 runner then passed private-loader startup and a synthetic
x86 serial `cI` control. These controls do not open an EGL device or qualify
Linux boot, a physical GPU, stock guest graphics, or presentation. The already
qualified private EGL and VirGL runtimes are reused byte-for-byte; the old v2
runtime and its source checkout remain unchanged.

| Artifact | Bytes | SHA-256 |
| --- | ---: | --- |
| GPU runner archive | 144,830 | `8affa05c309a5c6fdd8c5a7d8c43b036ba284abb7ce61da44d6af50bceed5e8c` |
| ARM64 runner | 295,496 | `77e5a81bb196b9f78237c8bfa49b520ef12dc636840be4c40e7ca43418dec2f2` |
| Runtime manifest | See receipt | `9861f4ffebac25beddc6c8b32cbbb8404c8d71b7f762343b2e2dca8400381195` |

The laptop artifact remains at
`C:\Users\mIrbI\Documents\Exoboot-Skrillex-Continuation\cab492c50379\p0\p1-gpu-runner-20261218-v3\gpu-runner-arm64-addon.tar.gz`.
Its complete metadata is [bundle-receipt.json](bundle-receipt.json) and
[out/MANIFEST.json](out/MANIFEST.json).

Raw stdout/stderr are preserved exactly, including empty streams and the
ELF header's trailing whitespace. All recorded command output hashes were
recomputed locally after export. The source change fixes translation in
Skrillex; no guest kernel, libc, cryptography library, Mesa or application
binary was patched.
