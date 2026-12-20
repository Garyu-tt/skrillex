# Native AMD64 register-half moves

The exact G07 instruction at libgallium +0x3dfbb1 is
**0f 16 c2** (MOVLHPS XMM0,XMM2). Write a register as [low64, high64].
With XMM0 = [a,b] and XMM2 = [c,d], the observed XMM0 becomes [a,c].
The reverse-direction control **0f 12 c2** (MOVHLPS XMM0,XMM2) gives
[d,b]. If both operands are the same register, the results are [a,a]
and [b,b] respectively. Other registers, PUSHFQ-visible flags and MXCSR
were unchanged.

The local libgallium-25.2.8-0ubuntu0.24.04.5.so is 43,554,640 bytes,
SHA-256 74a08df4f8e63b67f7500e996072a0d8f6c16359d0c04b10de765f8c6acb87dc.
Its executable LOAD segment starts at matching virtual and file offsets
0xcf000. At file offset 0x3dfbb1 the first eight bytes are
0f 16 c2 be 01 00 00 00. Only the first three form the instruction.
The library was inspected as data. It is unnecessary for the oracle.

## What was checked

The standalone GPL-3.0-or-later C source uses static assembler stubs in
the executable text section. A separate C loop constructs the expected
bytes and checks every stub before use. For each direction it covers
256 ordered XMM0–15 pairs with REX.R and REX.B selected by the operands
and all four REX.W/X combinations. The 64 low-register pairs are also
tested without REX. Each encoding is repeated without a segment prefix,
with FS (64) or GS (65), each with and without address override 67.
The ModRM is always register-direct. Neither segment base is modified.
All 13,056 encodings run with four integer bit patterns, including distinct
lanes, NaN and signed-zero bit patterns, and four masked MXCSR settings.

The assembly wrapper loads all 16 XMM registers, establishes known
arithmetic flags, samples RFLAGS around the call and saves all 256
register bytes plus MXCSR. It restores the caller's MXCSR. The C check
compares both halves of all registers to a pre-instruction snapshot
with one expected lane replacement. This checks successful legacy
register forms on Intel AMD64. It does not cover memory forms,
mandatory SIMD prefixes, VEX/EVEX, faults, guest translation or ARM64.

## Reproduction and results

Run from the source directory on Linux x86-64 LP64. The disassembly
commands show the two exact unprefixed cases in the stub table.

~~~sh
set -eu
for cc in gcc clang
do
    for opt in 0 2
    do
        out=$cc-O$opt
        "$cc" -std=c11 -O"$opt" -Wall -Wextra -Werror x64_movlhps_amd64.c -o "$out"
        timeout 5s "./$out"
        sha256sum "$out"
        code=$(nm -S --defined-only "$out" | awk '$4=="half_code"{print "0x" $1}')
        for i in 2 6530
        do
            pos=$((code + 16*i + 4))
            objdump -D -Mintel --start-address=$pos --stop-address=$((pos+3)) "$out" | tail -1
        done
    done
done
sha256sum x64_movlhps_amd64.c
~~~

Optional independent library check with GALLIUM set to the original ELF.

~~~sh
sha256sum "$GALLIUM"
readelf -Wl "$GALLIUM" | grep LOAD
objdump -d -Mintel --start-address=0x3dfbb1 --stop-address=0x3dfbb9 "$GALLIUM"
~~~

Native AMD64 under WSL, GenuineIntel, one CPU at nice 19. All four
executions exited zero with the same line.

~~~text
Legacy XMM register halves AMD64 PASS movlhps=26112 movhlps=26112 alias_each=1728 exact_each=4 stubs=13056
~~~

| Artifact | SHA-256 |
| --- | --- |
| x64_movlhps_amd64.c | 73a36c883fc825f14ab14b51ed554fe803eb63b20e9b1f3e448fb9587d9f3643 |
| GCC 15.2.0 -O0 | 82784fe313bac410bb664c75114763e1dee6c9b41f38ecd77470b2838d210578 |
| GCC 15.2.0 -O2 | 52f8ecf8a1d0e0d8976e7c4cf3fb006b8c8adf49cc18cb617d932b070a7de11f |
| Clang 21.1.8 -O0 | f129e67e7e78f2916e09e8fad0d48ca1b6efa97b006e49892c66632fa20fcd8f |
| Clang 21.1.8 -O2 | f97e8e825cf4a10465e599c5f727d12ea207f2aa45e536166f9253d097b3fdb8 |

Binary hashes depend on the local compiler, linker and platform.
