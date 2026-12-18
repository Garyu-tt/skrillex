# Optional GPU runner controls, 18 December 2026

This packet qualifies the hosted adapter and its ARM64 build. It does **not**
claim a booted distribution GPU driver, displayed guest application, physical
presentation, KDE, or an end-to-end accelerated guest.

## Source chain

- `94b39f59bd2e4036a76dbc427a3aa8ed890d46a5`: existing CPU12c/common transport/net runner.
- `fd03f98`: cherry-pick of the separately qualified GPU endpoint `a9dc6010`.
- `1b2866eae478ecb6a2ab24862eb29fe1fed82f62`: runner/provider and host controls.
- `675a57c66387e209f2a2d90806f9c6674ee8e06e`: CLC fix `2fce4f3071c74c81120d714a4cbe41726c334257` integrated without changing its production logic or test.
- `1b58c1f8b9fddc7788fc70e57dc2c4430202cf88`: respect an already defined POSIX feature level in the host VirGL adapter.

The final ARM64 source tree is `5add96ab44144a9a1a7e4c7669df08044d744bd6`.
Only the final two-line feature-macro guard differs in the GPU adapter from the
software controls. The portable GPU core, renderer ABI and actual upstream
library are unchanged. The CPU CLC change comes from the independently developed
translation fix; it is not a guest package change.

## Host controls

`validation.json` pins the host source files and initial controls. Both GL and
GLES used actual upstream virglrenderer 1.3.0 with explicit Mesa llvmpipe software
rendering. Each focused adapter run completed eight control requests, five real
renderer fences and a 16,384-byte texture upload/readback; all five created
contexts were destroyed. The occupied MMIO window rollback and teardown with
live resources were also exercised. The copied backing total was 49,152 bytes
in each direction per adapter run.

The CLI tests check opt-in behavior, default software rejection, native log and
guest serial separation, four independent MMIO device IDs and unchanged storage.
The old base CLI and network CLI passed unchanged. ASan and UBSan passed; LSan
was explicitly disabled because of the recorded executor/ptrace limitation.
`independent-runner-review.json` records a read-only peer review, not another
test execution.

## ARM64 result

| Artifact | Bytes | SHA256 |
| --- | ---: | --- |
| `gpu-runner-arm64-addon.tar.gz` | 144300 | `05502bc6587b313244a55f155b0c0224f6d43beaeb358347e87d0327846602b8` |
| `ld16-fixed-replay-gpu-virgl` | 295480 | `8fdac27db7d492d185390926f2708e7e344c9754efcf38bdfb91c1f093167ae9` |
| Runtime manifest | 8223 | `25df2360c71beb7b712261bb5fc269b295d4ab76be009777a991e9341ba5d9c4` |

The package is preserved at
`C:\Users\mIrbI\Documents\Exoboot-Skrillex-Continuation\cab492c50379\p0\p1-gpu-runner-20261218-v2\gpu-runner-arm64-addon.tar.gz`.
It reuses the already qualified private EGL and VirGL runtimes; it contains no
replacement library, kernel module, firmware or guest binary.

`arm64-v2/out/MANIFEST.json` records the exact commits, imports, library manifest
hashes, compiler SHA256, command lines and output hashes. This package is the
GPU-only ARM64 runner. The source also contains combined net/GPU targets, but
an ARM64 libslirp closure is not included in this package.

The Cortex-A57 qemu-aarch64 control successfully entered the runner via the
private dynamic loader (invalid CLI gives the expected exit 2). A separate
synthetic x86 serial stub ran through the native translator and emitted exactly
`cI`, then returned the runner's expected halted-result exit 3. No EGL device
was opened in these QEMU controls and no Linux boot is claimed.

`arm64-v1/clc-native.json` and the adjacent raw output record the native CLC test:
16,384 USIR flag combinations, CPL0/3 and ADC/fetch/prefix boundaries passed;
the AArch64 implementation passed as well. The static test binary SHA256 is
`4ea101abe1b37f42fd8e98b9582e5523dd32bcd865a04ab00c4521081192f4e8`.
The final build verifies that the CLC production source and test are identical
to that tested source revision, without repeating the test.

The initial v1 GPU compile failed under `-Werror` because the native forced
header had already selected glibc's POSIX 2024 feature level and the adapter
unconditionally redefined it as POSIX 2008. The failure and complete compiler
output are retained. The final v2 guard respects inherited feature selection;
strict warnings remain enabled. The original laptop checkout's HEAD and working
state were checked unchanged before and after each source import/build.

Raw stdout/stderr are preserved byte for byte, including empty files, serial
output without a terminal newline, and readelf's trailing space on its ELF magic
line. That one raw readelf file is excluded from whitespace style checks. Source
and documentation are checked normally.

## Physical handoff

After extraction to a new private RAM directory, the sole physical operator can
invoke:

```sh
sh ./run-gpu-replay.sh /absolute/qualified-egl-runtime /absolute/qualified-virgl-runtime \
  /absolute/original-bzImage /absolute/probe-initramfs 1536 3200000000 native \
  --profile16 --gpu-virgl=gl
```

Select `gles` to exercise the other API. Do not select `--gpu-software-test` for
a hardware acceptance run. Use the existing external watchdog and serial capture
process. Scanouts remain disconnected until a separately qualified native
presenter is attached. The next acceptance gate is the original guest
distribution's `virtio_gpu` module and its original module closure.
