# G09 stop in libXaw7 and Native18 word IMUL

The [physical G09 stop](https://github.com/Garyu-tt/exoboot/commit/a4c2e51f682ecdc8d16af7244ba98eef1bedcd5d)
followed a successful authenticated xdpyinfo and the dispatch of the client
supervisor. It does not establish that an xmessage window appeared. The
runner reported status 5 at RIP `00007ec001ceec44`. SHA-256 of the 15-byte
instruction window was `f1b30103c93d35a34e8fca8c0d0a136fafaa9d2cd879dae1cd63bc1070862da1`.

## Attribution

[g09_origin.py](g09_origin.py) scanned every 4 KiB block at offset 0xc44,
then searched all ELF bytes at every offset in the pinned stock ext4 and
the two original newc archives. The [report](origin.json) contains the
counts and full identities. Two byte matches occur in the same file.
Only `/usr/lib/x86_64-linux-gnu/libXaw7.so.7.0.0` at file and virtual offset
0x24c44 agrees with the RIP page offset. The second hit at 0x2cbbc does
not. The inferred load bias assumes page-aligned mapping of the RX segment.
No runtime map or symbol name is asserted. The script reads both inputs
without a mount.

~~~sh
python3 g09_origin.py "$EXT4" "$CPIO" "$FRESH_JSON"
cmp "$FRESH_JSON" origin.json
~~~

## Minimal reproduction

The six bytes `66 41 0f af 14 04` multiply DX by a signed word read at
R12 + RAX. The [probe](reproduce.c) uses -32768 and -1, a product one
above the signed limit. The low word stays 0x8000, so retirement and
the change in OF are essential. Run from a fresh export of the source tree
with D set to the absolute path of this evidence directory.

~~~sh
cp "$D/reproduce.c" .
make -s -f "$D/probe.mk" reproduce
./reproduce
~~~

| Stage | Mode | Status | Retired | RIP delta | RDX | CF/OF |
|---|---|---:|---:|---:|---|---|
| 55114fa | USIR | 5 | 0 | 0 | 0123456789ab8000 | 1/0 |
| Lifter only | USIR | 6 | 1 | 6 | 0123456789ab8000 | 1/1 |
| Lifter only | AArch64 under QEMU | 7 | 0 | 0 | 0123456789ab8000 | 1/0 |
| Lifter and emitter | AArch64 under QEMU | 6 | 1 | 6 | 0123456789ab8000 | 1/1 |

Status 6 is the expected one-instruction budget exit. MMIO count was zero
throughout. For AArch64 select SKR_X64_RUN_NATIVE in the probe, cross-compile
statically and use qemu-aarch64 -cpu cortex-a57.

## Implementation and checks

* Admit the word 0F AF form only in the flat system profile. REX.W still
  takes precedence. The application profile and the word immediate forms
  retain their previous rejection tests. Register slices preserve the
  upper 48 bits. CF and OF compare the exact signed product with the sign
  extension of its low word. SF, ZF, AF and PF are undefined.
* The stateful AArch64 emitter plans and emits a 32-bit MUL followed by
  extraction of the low 16 bits before spilling. Its byte multiply remains
  unsupported. The emitter regression zero-extends the result for inspection.
* The [AMD64 oracle](oracle/README.md) runs 4,261,504 hardware checks per
  build. The exact memory form accounts for 553,088.
* The system regression covers eight encodings, a 13 by 13 matrix with four
  initial flag pairs, two successful page edges and one precise missing-page
  fault for each memory form. That gives 5,414 executions per mode.
  The original paged, emitter and byte rotate regressions also passed.
* [sequence](sequence/sequence.c) reads a 48-byte window directly from the
  pinned ELF, checks both digests, and runs its prologue and ten-instruction
  loop with six factors and thirteen signed inputs spanning two pages.
  It checks the destination word and flags at each multiply, both output
  arrays, adjacent bytes, branch targets, registers and final flags. The
  [result](sequence/result.txt) includes 798 instructions in short steps and
  798 continuously per mode. A wrong input was refused in all three builds.

~~~sh
make -j2 build/x64_imul_word_regression build/aarch64/x64_imul_word_regression
build/x64_imul_word_regression
qemu-aarch64 -cpu cortex-a57 build/aarch64/x64_imul_word_regression
cd "$D/sequence"
sh compile-core.sh "$SOURCE" "$NEW_OBJECTS"
sh check-sequence.sh "$SOURCE" "$NEW_OBJECTS" "$ORIGINAL_LIBXAW7" "$NEW_RESULTS"
~~~

The ELF is supplied locally. No guest library or system image is included.
The replay uses synthetic data. AArch64 results here are from QEMU.
A separate hardware run is required for Native18 and the virtual display.
