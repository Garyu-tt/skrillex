#!/bin/sh
# x86-64 Linux/glibc, run as an ordinary user from this directory.
set -eu
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cc -std=c11 -Wall -Wextra -Werror -pedantic -I../../../include xm_check.c ../../../source/machine.c -o "$work/model"
"$work/model"
cc -std=c11 -Wall -Wextra -Werror -pedantic div_native.c -o "$work/native"
timeout 3 "$work/native" > "$work/context"
python3 - "$work/context" <<'PY'
import struct
import sys
from pathlib import Path
sig, code, address, rip, instruction, trap, error, mxcsr, dst, src = struct.unpack(
    "<10Q", Path(sys.argv[1]).read_bytes())
assert (sig, code, trap, error) == (8, 3, 19, 0)
assert rip == address == instruction
assert (mxcsr, dst, src) == (0x1d84, 0x40800000, 0)
print(f"SIGFPE/FPE_FLTDIV at DIVSS {rip:#x}, trap {trap}, MXCSR {mxcsr:#x}, XMM0.low {dst:#x}")
PY
