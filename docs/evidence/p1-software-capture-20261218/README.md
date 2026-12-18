# Software frame receiver: real host controls

Source commit: `fd4323a56081f04867533c02b8e7680a9f2edcf9`.
Source tree: `3d36cb92ccd32c933d60ccfa0013281c461686f5`.
The running first full Ubuntu candidate remains the separate frozen `082cee6`.
No whole guest, physical host or network replay was performed for this packet.

## Qualified result

`control-02-result.json` is the final ordinary control: exit 0 in 0.467 seconds.
It includes actual nonuniform GL textures, PBO/pack state isolation, cursor and
resource lifetime, fail-closed bounds/write paths, SHA256 file verification,
real upstream VirGL 2D RGBA/BGRA resources via standard split rings, and a tiny
translated CLI initialization check. Actual renderer identity is Mesa llvmpipe
LLVM 19.1.7, OpenGL 4.5, Mesa 25.0.7-2+deb13u1. This is software evidence only.

The captured `.rgba` and JSON files are retained. In `control-02/virtio/`, every
pixel of the selected 32x24 crop was checked against independent uploaded guest
bytes for both actual VirGL formats 67 and 1. The receiver exposes one connected
scanout only with a complete real sink. The CLI test draws nothing and correctly
records zero frames; it is not a desktop rendering result.

| Artifact | Bytes | SHA256 |
|---|---:|---|
| `ld16-reference-software-capture` | 374696 | `d7fc414c5fcd18f052fcfec272cbccf82005c787a1ca6301d83b34be3d6467cb` |
| `replay-software-output` | 110280 | `8bd196844ade56e71c8c34112b8605d3f8cb65989bbc871213b45e6ee4df2d3a` |
| ASan/UBSan test binary | 1502176 | `1125d59f2627d4e58051f55b9d4ae6a12b6367b2f9ca28ab51ed3bbd86dc3e12` |

The binaries remain in the isolated worktree's `build/` directory; the packet
contains source/build recipes, flags, receipts and raw results. `exact-source.json`
verifies that all compiled production/test bytes match the clean frozen commit,
and that the ordinary binary hashes still match the build receipts.

## Preserved qualification boundaries

`build-first-*` / `control-01*` preserve an earlier narrow host texture test.
Subsequent source review of upstream VirGL's top-origin transfer/storage rule
showed that a resource crop must translate Y before GL readback. The final
implementation records the unchanged source rectangle and the actual GL read
rectangle, retains raw row order and does no guessed BGRA/swizzle conversion.
The final control adds actual top-origin RGBA/BGRA resource crops through VirtIO.
Do not use the earlier control as qualification of the final crop semantics.

The first sanitizer process completed its test assertions, then LeakSanitizer
reported that it cannot operate under this host's ptrace environment and exited
1. Its raw output is preserved in `asan-control.*`; this is not a passing leak
check. `asan-control-r2.*` runs the identical frozen sanitizer binary with leak
detection disabled: ASan and UBSan pass (exit 0, 0.872 seconds), followed by the
independent SHA256 oracle. This qualifies memory/undefined-behavior checks in
the instrumented code, not leak freedom or uninstrumented Mesa internals.

## Independent source review

`/root/exoboot_audit` read the production factory without edits or test reruns
and reported no blocking finding. The review checked borrowed pointer lifetime,
FBO/PBO/pack restoration, top-origin crop convention, synchronous reset and EGL
owner/borrower cleanup. Two explicit limitations are preserved in the user docs:
latest RGBA and JSON are individually atomic, requiring digest/re-read validation
as a pair; the 512 MiB archive check is not a total-directory quota because
cursor/latest/partial/metadata/event files have additional bounded usage.

See `../../software-frame-capture.md` for invocation, limits, file-reading rules
and the exact ownership contract. The raw packet manifest records byte hashes;
it does not transform software tests into physical acceptance evidence.
