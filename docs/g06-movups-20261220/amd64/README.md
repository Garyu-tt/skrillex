# FS-relative MOVUPS on native AMD64

The standalone test x64_fs_movups_amd64.c uses Linux x86-64 LP64, the normal thread pointer at FS.base, and direct instruction bytes. Its source is GPL-3.0-or-later. SHA-256 of the source is 5a3b1c73aa14e053e515b90fba689c86e57b05df7505c3653cc5c42fc0319a78.

The original 345,528-byte libEGL_mesa.so.0.0.0 has SHA-256 331e401f6b301ceb2ec07cc80b5819a5e0e6ae8143e0b8cd559cb59e7f9251c6. Direct byte checks and disassembly found these stores to FS-relative addresses. File offsets coincide with image-relative addresses in this executable segment.

| Store from XMM0 | Encoded bytes | Image offsets |
| --- | --- | --- |
| FS:[RAX] | 64 0f 11 00 | 0x1e024, 0x1e074, 0x1e0c4, 0x1e604 |
| FS:[RAX+16] | 64 0f 11 40 10 | 0x1e028, 0x1e078, 0x1e0c8, 0x1e608 |
| FS:[RAX+32] | 64 0f 11 40 20 | 0x1e041, 0x1e091, 0x1e0e1, 0x1e619 |

The test chooses RAX by subtracting the thread pointer and encoded displacement from the address of a private buffer using unsigned pointer-sized arithmetic. It never writes the FS register, changes its base, writes thread-local data or invokes Mesa. It compares all bytes of two writable pages, with inaccessible guard pages on both ends. The load control first changes the test bytes independently, then uses the matching MOVUPS load encoding with opcode 0f 10 and checks both the source pages and a destination buffer with surrounding sentinels. The three loads are additional controls.

Per direction the test covers three encodings, four patterns and 34 locations. These include all 16 alignment residues inside a page, a 16-byte range ending exactly at the boundary, every possible split of a 16-byte operand across two writable pages and both outer guard edges. The zero vector matches Mesa's initialization. The additional patterns check byte preservation independently of floating-point interpretation.

## Reproduction

Run in a private local build directory with a Linux AMD64 GCC or Clang toolchain and GNU objdump. The library is only needed to repeat the optional disassembly check.

~~~sh
set -eu
for cc in gcc clang
do
    "$cc" -std=c11 -O2 -Wall -Wextra -Werror -fno-strict-aliasing \
        x64_fs_movups_amd64.c -o "test-$cc"
    timeout 5s "./test-$cc"
    objdump -d -Mintel "./test-$cc" | grep -E '64 0f 1[01]'
    "$cc" -std=c11 -O0 -Wall -Wextra -Werror x64_fs_movups_amd64.c -o "debug-$cc"
    timeout 5s "./debug-$cc"
    objdump -d -Mintel "./debug-$cc" | grep -E '64 0f 1[01]'
done
sha256sum x64_fs_movups_amd64.c test-gcc test-clang
~~~

~~~sh
sha256sum "$MESA_EGL"
objdump -d -Mintel "$MESA_EGL" | grep -E '64 0f 11 (00|40 (10|20))'
~~~

## Result

Native AMD64 on WSL with the Intel CPU vendor ID, one core at nice 19. GCC 15.2.0 and Clang 21.1.8 each passed at both optimization levels. Each binary contained the exact three stores and three load controls once each in the disassembly. All four executions printed the same result.

~~~text
FS MOVUPS AMD64 PASS stores=408 loads=408 split_each=180 page=4096
~~~

| Local optimized binary | SHA-256 |
| --- | --- |
| GCC | 5cc2471e7270730b81dcc8cd28cbababa08823d50e8ef32d8efb1e7586eb6fd1 |
| Clang | 565fa9cd618b12562369b7adfa969ae85620bc222cef3b5517a0da4844ee130b |

Binary digests are toolchain-specific. This checks successful memory transfers on an AMD64 processor. Fault delivery, page-table side effects, guest translation, the surrounding Mesa routine and physical ARM64 execution require separate tests.
