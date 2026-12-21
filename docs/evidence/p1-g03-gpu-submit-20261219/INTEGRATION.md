# Completed-submit diagnostics on top of 6c019e7

The four affected source files match Native11's eb8e343d base before this
change. The guest and the running Native11 were untouched. The record in
[host-results.json](host-results.json) covers the candidate host checks.
The [field guide](GPU-SUBMIT-STATS.md) defines the diagnostics and limits.

On 2026-12-19 UTC the two standalone endpoint regressions built from the
integrated source passed on WSL x86-64 and qemu-aarch64 -cpu cortex-a57.
Both targets use the existing mocked renderer fixture. The two stdout files
were byte-identical within each mode. Neither target runs a desktop.

| Build | SHA-256 |
| --- | --- |
| Enabled AMD64 binary | af507e27e2801c574eaccc42c4a5ab178d68d4380eac75705ad8aa751c17a375 |
| Enabled AArch64 binary | 86e0dc033c727662aa69ffb8b45358597dff47b209a75692bd356b1a6a6dcc6f |
| Enabled stdout | 8492168a2bfa4a544f114e3cf2ddfa2bd3c2d4e15d4454ba156df145da133157 |
| Default AMD64 binary | 6705327ea317e1830e3202169b501ca71a887a9162ea353b7c64c11290193f28 |
| Default AArch64 binary | b81381cac9aa7f00102f22ba93da3c2a1ac12826af4cf3fded36bd7b30392119 |
| Default stdout | 6d6710c5d724cee6516c04b88afc728ec22256a5e2263b02adbfdfd3c7f4178b |

Run from the repository root in a fresh build directory per mode.

```sh
set -eu
for mode in enabled default; do
    out=$(mktemp -d)
    flags=-Iinclude
    if [ "$mode" = enabled ]; then flags="$flags -DSKR_DIAGNOSTIC_GPU_SUBMITS"; fi
    make BUILD_DIR="$out" CPPFLAGS="$flags" "$out/virtio-gpu" "$out/aarch64/virtio-gpu"
    "$out/virtio-gpu" > "$out/amd64.out"
    qemu-aarch64 -cpu cortex-a57 "$out/aarch64/virtio-gpu" > "$out/arm.out"
    cmp "$out/amd64.out" "$out/arm.out"
    sha256sum "$out/virtio-gpu" "$out/aarch64/virtio-gpu" "$out/amd64.out"
done
```
