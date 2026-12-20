# G09 two-operand 16-bit IMUL on native AMD64

The six G09 bytes from libXaw7, `66 41 0f af 14 04`, decode as
`imul dx, WORD PTR [r12+rax*1]`. This standalone oracle executed them
directly on an Intel x86-64 CPU under Linux in WSL. It uses private test
data. It does not need the library, a guest memory dump or a translator.

## Result per build

| Forms | Checks |
|---|---:|
| G09 memory operand, REX.B | 553,088 |
| R10W from [R12+R9], REX.RXB | 553,088 |
| DX or R10W from CX or R9W, all four ordered choices | 2,103,552 |
| DX from DX and R10W from R10W | 1,051,776 |
| Total | 4,261,504 |

The exact G09 encoding produced 539,544 overflows and 13,544 products
that fit. The full breakdown is in [result.txt](result.txt). GCC 15.2.0
and Clang 21.1.8 at -O0 and -O2, plus Clang -O2 with UBSan, all exited
zero with empty stderr and identical 224-byte stdout.

## Checks

The C side independently forms the operand-size prefix, optional REX,
opcode, ModRM and SIB from register numbers. It checks every executable
stub's instruction boundaries and bytes, including an explicit comparison
against the G09 witness. The assembly samples RFLAGS around the instruction
with each of the four possible incoming CF/OF combinations.

The reference multiplies two explicitly sign-extended 16-bit values in
signed 32-bit arithmetic. Bits 15 through 0 replace the destination word.
Bits 63 through 16 must remain intact. CF and OF must both equal one
exactly when the signed product falls outside [−32768, 32767]. SF, ZF,
AF and PF are undefined for IMUL and are ignored. The check compares
all six observed 64-bit registers, the two source bytes and the final
contents of the scratch region.

Twenty edge values are crossed with one another. Each memory form repeats
them at all 16 alignments modulo 16, across a 4 KiB page boundary and at
the last two readable bytes before an inaccessible page. A second sweep
uses each of the 65,536 possible words once on each side via a permutation.
A fixed xorshift sequence supplies another 65,536 pairs. The self-alias
forms square the original destination. The experiment covers successful
loads and representative register encodings. It makes no claim about
fault delivery, undefined flags, every operand pair, the original runtime
operand values or the AArch64 implementation.

## Reproduce

Run in a writable copy of this directory under Linux x86-64 LP64 with
4 KiB pages and an executable current directory.

```sh
set -eu
build() {
    cc=$1
    shift
    "$cc" -std=c11 -Wall -Wextra -Wpedantic -Werror "$@" imul16.c -o imul16
    ./imul16 > actual.txt 2> errors.txt
    test ! -s errors.txt
    cmp result.txt actual.txt
}
for cc in gcc clang; do
    build "$cc" -O0
    build "$cc" -O2
done
build clang -O2 -fsanitize=undefined -fno-sanitize-recover=all
objdump -Mintel -d imul16 | grep -A1 -E '<code_[a-z0-9_]+>:$'
sha256sum imul16.c result.txt
```

```text
636c150e5325a7902e428a2bc780f245d56ac3fce116311bdae82f48b019f872  imul16.c
6afb0b8fca481ce50667d97ab5d5c3d39fecf5afa4b90277881a4a92190fd051  result.txt
```
