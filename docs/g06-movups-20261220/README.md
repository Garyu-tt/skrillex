# G06 MOVUPS in the Ubuntu EGL driver

The [terminal observation](https://github.com/Garyu-tt/exoboot/tree/28f4661e0665e79425e5006b1829f65e19f70334/docs/evidence/p1-g06-native14-physical-20261220/G06-CLOSURE-CHECK.md) records the unsupported instruction on 20 December 2026 at 07:22:25 UTC. The original guest stopped before Xorg readiness. There was no authenticated client command or frame capture.

## Attribution

RIP was `0000742c480f7024`. SHA-256 of the 15-byte window was `6c50696b89535543dbb28b3f0551eefba2beb99f10d327b2d7572c8bf096aa28`.
[The offline audit](g06_origin.py) hashes 786,432 raw ext4 block windows at offset 0x024 and then searches the reconstructed ELF files at every byte. The original 3 GiB ext4 contains 2,748 ELF files. The two diagnostic newc archives contain another 20.
[The report](origin.json) identifies three byte matches in libEGL_mesa.so.0.0.0. Only the .text location at image address 0x1e024 has the observed page offset. The others have image addresses 0x1e074 and 0x1e0c4. The inferred bias is 0x742c480d9000. No live process map or function symbol was available.

The failing encoding `64 0f 11 00` transfers all 16 bytes from XMM0 to FS:[RAX]. The full address decoder used to admit no-mandatory-prefix moves only for low and high half stores. The older flat MOVUPS path could not decode this FS prefix. Admitting the operation alone would have selected a four-byte scalar width. The change routes both MOVUPS directions through the existing checked XMM move path with width 16 and no alignment requirement. It retains the scalar and half-store widths. The older test for a noncanonical R12 address now requires the precise #GP with unchanged CR2. Previously refused MOVUPS forms are covered by explicit decoding, transfer and exception checks. The default profile and guest inputs are unchanged.

## Reproduction

Run from the root of a clean checkout. Use the original private inputs with the hashes in origin.json. Choose a new output directory. The audit never mounts or executes an input. The fixture loads the 47 bytes from the original shared object as data.

~~~sh
set -eu
D=docs/g06-movups-20261220
OUT=$(mktemp -d)
python3 -B "$D/g06_origin.py" "$EXT4" "$CPIO" "$OUT/origin.json"
cmp "$D/origin.json" "$OUT/origin.json"
echo "331e401f6b301ceb2ec07cc80b5819a5e0e6ae8143e0b8cd559cb59e7f9251c6  $EGL" | sha256sum -c -
X=$(make -s --eval='listtest:;@echo $(X64_TEST)' listtest)
for name in reproduce sequence; do
    gcc -std=c11 -O2 -Wall -Wextra -Werror -pedantic -Iinclude -Itests \
      -DSKR_DIAGNOSTIC_TRACK_OS_XMM -UNDEBUG "$D/$name.c" $X -o "$OUT/$name"
done
"$OUT/reproduce"
"$OUT/sequence" "$EGL"
make build/x64-sse-movups build/x64-sse-movups-default build/aarch64/x64-sse-movups
build/x64-sse-movups
build/x64-sse-movups-default
qemu-aarch64 build/aarch64/x64-sse-movups
~~~

Compare reproduce.c with the pre-change files at 5cb0883777e67d136f34a49ddf9641c0df5a9669. The one-instruction budget makes the post-fix result a normal budget stop.

~~~text
status=5 retired=0 delta=0 changed=0 width=0 xmm_match=0
status=6 retired=1 delta=4 changed=1 width=16 xmm_match=1
~~~

GCC and Clang on x86-64 passed the eight-instruction sequence from 0x1e020 through 0x1e04e, excluding RET. Each instruction runs with a one-instruction budget and shared CPU and guest memory state. Synthetic input includes a negative TLS offset, a self-pointer and a 48-byte record crossing a page. PXOR, the three vector stores, the two dword stores, the byte store and ADD produce the expected record, unchanged adjacent memory and final RAX. The AArch64 cross-build under QEMU also passed in both USIR and native-code modes.

The regression executes 5,676 cases per mode. It covers three observed stores, 5,120 memory cases, 512 register cases, nine second-page failures and 32 control and exception cases. The native [AMD64 comparison](amd64/README.md) separately checks 408 stores and 408 loads per binary on a real Intel processor. The software runs do not establish execution on the Switch, Xorg readiness, a visible frame or guest 3D.
