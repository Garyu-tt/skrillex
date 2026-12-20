# Legacy XMM half moves at the G07 Mesa stop

## Physical input

The [G07 archive](https://github.com/Garyu-tt/exoboot/tree/cb6855e5141deaf1f5769ee14b959e57c2d4478c/docs/evidence/p1-g07-native15-physical-20261220/G07-CLOSURE-CHECK.md)
records the physical Switch Lite stop at 13:51:36 UTC on 20 December
2026. Native15, source 4e985fba8565c2a4dc59bc5fed15eabe93185793,
retired 5,831,241,971 instructions in 723,414 calls. The guest had reported
DRI2 setup complete, selected virtio_gpu and begun GLX initialization.
There was no ready X display or client capture.

At RIP `0000741b801dfbb1` the logged 15-byte fingerprint was
`038329503c06bea54cf64b27c10670dda390c3361e384beb666d5957c7ae5219`.
The [offline attribution](origin.json) identifies a single matching
4 KiB page offset among all 786,432 ext4 blocks. The corresponding
15 bytes occur exactly once in the inspected regular ELF files and
nowhere in the diagnostic initramfs ELF files. The owner was inode
7196, libgallium-25.2.8-0ubuntu0.24.04.5.so, .text offset relative
to the ELF base 0x3dfbb1. File and virtual offsets agree within the
executable PT_LOAD. The inferred load bias is 0x741b7fe00000. No live
mapping or function symbol was used.

## Reproduction and fix

The first three bytes, `0f 16 c2`, select MOVLHPS xmm0,xmm2.
With the XMM diagnostic profile, the previous decoder recognized the
memory operand MOVHPS and rejected the register operand. The minimal
[fixture](reproduce.c) runs just those three bytes in a fresh machine.

| Build | Status | Retired | RIP delta | Low preserved | High equals source low |
|---|---:|---:|---:|---|---|
| Native15 sources | 5 | 0 | 0 | yes | no |
| Patched | 6 | 1 | 3 | yes | yes |

Status 6 is the expected one-instruction budget exit. Neither case
accessed MMIO. The shared legacy prefix decoder selects only NP 0F 12
and NP 0F 16 with a register operand. The copy transfers the opposite
64-bit half, preserving the other half. Source and destination occupy
disjoint ranges even on a self-copy. Existing memory forms retain their
own decoder. LOCK raises #UD. REX.W and REX.X have no effect here.
The default profile remains unchanged.

## Independent measurements

* [Intel AMD64](oracle/README.md) under WSL, GCC and Clang at O0 and O2.
  All four native runs passed 26,112 cases in each direction, including
  aliases and complete XMM, flags and MXCSR checks.
* [Regression](../../../tests/x64_movlhps_regression.c) covers the exact
  witness and 8,192 combinations of direction, registers, REX.W/X and
  optional FS, GS or address-size prefix. Additional checks cover REX
  ordering, the length limit, prefix aliases, memory forms and #UD/#NM
  priority. The case count printed on success excludes these extras.
* [Sequence](sequence.c) reads 64 original bytes at 0x3dfba0, through the
  MOVAPS store at 0x3dfbdc. All 15 single steps including two UNPCKLPS,
  MOVLHPS, TLS accesses and the final packed store passed with synthetic
  stack, segment and relocation data. The four packed 32-bit values
  matched the original low lanes of XMM0 to XMM3. GCC, Clang and an
  AArch64 cross-build under QEMU Cortex-A57 passed. These offline tests
  cannot establish a physical Native16 result or desktop readiness.
* During sanitizer testing the larger SSE fixture formed pointers from
  guest virtual addresses before subtracting the base. The updated
  fixture subtracts integer addresses before adding a bounded offset
  to a host array. Both test programs passed Clang ASan and UBSan after this change.

## Replay

From the repository root in Bash, provide read-only originals in
STOCK_EXT4, G02_CPIO and GALLIUM. Use a fresh temporary directory.
Keep the private disk, CPIO and library out of the evidence directory.

```bash
set -euo pipefail
D=docs/evidence/p1-native16-gallium-20261220
T=$(mktemp -d)
python3 -IB "$D/g07_origin.py" "$STOCK_EXT4" "$G02_CPIO" "$T/result.json" >/dev/null
cmp "$T/result.json" "$D/origin.json"
echo "74a08df4f8e63b67f7500e996072a0d8f6c16359d0c04b10de765f8c6acb87dc  $GALLIUM" | sha256sum -c -
make BUILD_DIR="$T" "$T/x64_movlhps_regression" "$T/x64_movlhps_regression-default" \
    "$T/x64-system-sse-move" "$T/aarch64/x64_movlhps_regression"
"$T/x64_movlhps_regression"
"$T/x64_movlhps_regression-default"
"$T/x64-system-sse-move"
qemu-aarch64 -cpu cortex-a57 "$T/aarch64/x64_movlhps_regression"
for name in reproduce sequence
do
  cc -std=c11 -O2 -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -Iinclude -Itests "$D/$name.c" \
    source/{usir,usir_opt,aarch64_emit,native_code,block_cache,x64_lift,x64_run,x64_aot}.c \
    source/{pe64_image,elf64_image,x64_interrupt,x64_lapic,x64_mmu,machine,x64_syscall,x64_cpuid}.c \
    -o "$T/$name"
done
"$T/reproduce"
"$T/sequence" "$GALLIUM"
```
