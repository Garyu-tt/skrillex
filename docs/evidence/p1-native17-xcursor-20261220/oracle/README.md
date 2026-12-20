# Native AMD64 byte rotates

This Linux x86-64 control includes `D2 C0` (ROL AL, CL). It compares hardware
with a C model on synthetic register values. All instructions are fixed at
assembly time in executable text. The program never turns runtime data into
code. Each test samples RFLAGS around one rotate and compares all 64 bits of
RAX, RCX, RDX, RSI and R8. The assembler blocks keep clear of the red zone.

The two WSL builds used GCC 15.2.0 and Clang 21.1.8. Each passed 109,314,048
cases and produced the identical checked output in `result.txt`. Reproduce
from this directory with GNU binutils and Python 3 in a fresh build directory.

```sh
set -eu
build=$(mktemp -d ./rotate.XXXXXXXX)
export TMPDIR="$build"
for cc in gcc clang
do
    "$cc" -std=c11 -O2 -Wall -Wextra -Werror -mno-red-zone \
        x64_byte_rotate_oracle.c -o "$build/$cc"
    objdump -d -Mintel "$build/$cc" > "$build/$cc.asm"
    python3 -B check_encodings.py < "$build/$cc.asm" > "$build/$cc.txt"
    "$build/$cc" >> "$build/$cc.txt"
    cmp result.txt "$build/$cc.txt"
done
cat "$build/gcc.txt"
```

The disassembly check requires 3,612 exact opcode sequences under their
respective functions. Both directions cover AL, AH, CL, CH, DH, SIL and R8B.
DH and SIL share the same ModR/M with a different REX prefix. R8B tests REX.B.
All 256 input bytes and all 64 combinations of CF, OF, PF, AF, ZF and SF are
used. Each D2 or C0 operand covers all 256 counts. With D2 targeting CL, the
count and input byte are the same value. D0 and C0 with immediate 1 are distinct.

| Masked count m = count & 31 | Data and flags checked |
|---|---|
| 0 | All register bits and all six arithmetic flags unchanged. |
| 1 | Rotate by one. CF is result bit 0 for ROL or bit 7 for ROR. OF is result bit 7 XOR CF for ROL or result bits 7 XOR 6 for ROR. |
| 2–31 | Rotate by m modulo 8. CF follows the same result-bit rule, including m = 8, 16, 24. OF is undefined and excluded, including m = 9, 17, 25. |

PF, AF, ZF and SF always retain their input values. Two negative controls
were checked locally. Removing the disassembly line for D2 C0 was detected.
Changing the model to preserve CF for every multiple of eight failed on
AL = 0, CL = 8, input CF = 1. Hardware returned AL = 0, CF = 0.

Scope is register semantics only. Memory faults, instruction decoding in
Skrillex, translated execution and application progress need separate tests.
