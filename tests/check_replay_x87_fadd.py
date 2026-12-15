#!/usr/bin/env python3
import os
import pathlib
import struct
import subprocess
import sys
import tempfile

from linux_replay_cli import image

tail = bytes.fromhex("bf 00 00 20 00 dd 37 89 fe ba f8 03 00 00 b9 6c 00 00 00 8a 06 ee ff c6 ff c9 75 f7 f4")
m = 1 << 63
def frame(a, b, top, cw=0x37f):
    state = bytearray(bytes.fromhex("7f03ffff 0000ffff ffffffff") + bytes(96))
    struct.pack_into("<H", state, 0, cw)
    struct.pack_into("<H", state, 4, 0x200 | top << 11)
    other = (top+1)&7
    tag = 0xffff & ~(3 << 2*top) & ~(3 << 2*other)
    tag |= (a[0]==0 and a[1]&0x7fff==0) << 2*top
    tag |= (b[0]==0 and b[1]&0x7fff==0) << 2*other
    struct.pack_into("<H", state, 8, tag)
    struct.pack_into("<QH", state, 28, *a)
    struct.pack_into("<QH", state, 38, *b)
    return state

def hexlist(b):
    return ",".join(map(str, b))

cases = [
    ((m, 0x3fff), (m, 0x3fff)),         # carry and normalization
    ((m, 0x3fff), (m, 0x3ffe)),         # alignment and fraction
    ((m, 0x3ffe), (m, 0x3fff)),         # same result, opposite order
    ((m, 0xbfff), (m, 0xbffe)),         # both negative
    ((m, 0x3fff), (m, 0xbffe)),         # opposite signs
    ((m, 0x3ffe), (m, 0xbfff)),         # swap signs with exponent
    ((m+1, 0x3fff), (m, 0xbfff)),       # deep left normalization
    ((m, 0x3fff), (m+1, 0xbfff)),       # equal exponents, negative result
    ((m, 0x3fff), (m, 0x3fc0)),         # largest exact exponent gap
    ((m, 1), (m, 1)),                   # smallest inputs
    ((m, 0x7ffd), (m, 0x7ffd)),         # largest result exponent
]
variants = [(frame(a, b, top), b"\xd8\xc1")
            for a, b in cases for top in range(8)]
variants += [(frame(*cases[4], top), b"\xd8\xc0") for top in range(8)]
zeros = [(0, 0), (0, 0x8000)]
normals = [(m, 0x3fff), (m, 0xbfff)]
zero_cases = [(a, b) for a in zeros for b in zeros] + \
             [(a,b) for a in zeros for b in normals] + \
             [(a,b) for a in normals for b in zeros] + \
             [(normals[0], normals[1]), (normals[1], normals[0])]
variants += [(frame(a, b, top, 0x37f | rc << 10), b"\xd8\xc1")
             for a,b in zero_cases for top in range(8) for rc in range(4)]
round_cases = [
    ((m, 0x3fff), (m, 0x3fbf)),      # even tie
    ((m+1, 0x3fff), (m, 0x3fbf)),    # odd tie
    ((m, 0x3fff), (m+1, 0x3fbf)),    # just above half
    ((m, 0x3fff), (m, 0x3fbe)),      # below half, sticky
    ((m, 0x3fff), (m+1, 0x3fff)),    # rounding after carry
    ((2*m-1, 0x3fff), (m, 0x3fbf)),  # rounding causes exponent carry
    ((m, 0x3fff), (m+3, 0x3ffe)),    # discarded alignment bit
    ((2*m-1, 0x3fff), (2*m-2, 0x3ffe)), # carry with fractional bits
]
variants += [(frame((a[0], a[1] | sign), (b[0], b[1] | sign),
                    top, cw=0x37f | rc<<10), b"\xd8\xc1")
             for a,b in round_cases for sign in (0, 0x8000) for top in (0, 7) for rc in range(4)]
submag_cases = [
    ((m, 0x3fff), (m, 0x3fbf)),     # exact after one left shift
    ((m, 0x3fff), (m+1, 0x3fbf)),   # just over half before normalization
    ((m+1, 0x3fff), (m, 0x3fbf)),   # rounds at original exponent
    ((m+2, 0x3fff), (m, 0x3fbf)),   # prefer even at the tie
    ((m+1, 0x3fff), (m+1, 0x3fbf)), # just under halfway after borrowing
    ((m, 0x3fff), (2*m-1, 0x3ffe)), # cancel almost all bits
    ((m, 0x3fff), (m+3, 0x3ffd)),   # fraction after left shift
]
variants += [(frame((a[0], a[1] | sign), (b[0], b[1] | (sign ^ 0x8000)),
                    top, cw=0x37f | rc<<10), b"\xd8\xc1")
             for a,b in submag_cases for sign in (0, 0x8000) for top in range(8) for rc in range(4)]
variants += [(frame((a, 0x3fff | sign), (b, (0x3fff-gap) | (sign ^ 0x8000)),
                    top, cw=0x37f | rc<<10), b"\xd8\xc1")
             for a in (m, m+1) for b in (m, m+1, 2*m-1) for gap in (65, 66, 127)
             for sign in (0, 0x8000) for top in (0, 7) for rc in range(4)]
base_count = len(variants)
for pc, cut in ((0, 40), (2, 11)):
    step = 1 << cut
    pc_cases = [
        ((m + step//2, 0x3fff), (0, 0)),    # half to even, zero addend
        ((0, 0), (m + 3*step//2, 0x3fff)),  # exactly half, odd
        ((m + step//2 + 1, 0x3fff), (0, 0)),  # above half
        ((m + step//2 - 1, 0x3fff), (0, 0)),  # below half
        ((2*m - step//2, 0x3fff), (0, 0)),    # exponent carry
        ((m, 0x3fff), (m+1, 0x3fff)),         # addition carries first
        ((m + step//2, 0x3fff), (m, 0x3f00)),  # tie broken upward by sticky
        ((m + step//2, 0x3fff), (m, 0xbf00)),  # tie broken downward after borrow
        ((m, 0x3fff), (2*m-1, 0xbffe)),       # close cancellation
    ]
    variants += [(frame((a[0], a[1] ^ sign), (b[0], b[1] ^ sign),
                        top, cw=0x7f | pc<<8 | rc<<10), b"\xd8\xc1")
                 for a,b in pc_cases for sign in (0, 0x8000) for top in (0, 7) for rc in range(4)]
if os.environ.get("SKRILLEX_X87_TEST_FAST"):
    variants = variants[:base_count:53] + variants[base_count:]
with tempfile.TemporaryDirectory() as tmp:
    base = pathlib.Path(tmp)
    kernel, asm, oracle = (base / n for n in ("kernel", "oracle.c", "oracle"))
    cmd = sys.argv[1:] + [str(kernel), "-", "32", "1000", "reference"]

    def guest(state, op):
        payload = (bytes.fromhex("dd 25 fa 01 00 00") + op + tail).ljust(512, b"\x90") + state
        program = image()
        program[3072:3072 + len(payload)] = payload
        kernel.write_bytes(program)
        return subprocess.run(cmd, capture_output=True, timeout=30)

    asm.write_text("#include <stdio.h>\nint main(void){unsigned char out[108];\n" +
        "\n".join('{unsigned char in[108]={' + hexlist(state) + '}; ' +
            '__asm__ volatile("frstor %1; .byte ' + hexlist(op) +
            '; fnsave %0" : "=m"(out) : "m"(in) : "memory"); fwrite(out,1,108,stdout);}'
            for state, op in variants) + '\nreturn 0;}')
    subprocess.run(["cc", str(asm), "-o", str(oracle)], check=True)
    native = subprocess.check_output([str(oracle)])
    def normalized(state):
        return (state[:2], int.from_bytes(state[4:6], "little") & ~0x4500,
                state[8:10], state[28:48])
    for i, (state, op) in enumerate(variants):
        q = guest(state, op)
        assert q.returncode == 3 and b"guest halted" in q.stderr and len(q.stdout) == 108, q
        expected = native[i*108:(i+1)*108]
        assert normalized(q.stdout) == normalized(expected), (i, q.stdout.hex(), expected.hex())

    rejects = [frame((m, 0x7ffe), (m, 0x7ffe), 0),
               frame((m, 0x3fff), (m, 0x3fbf), 0, 0x35f),
               frame((m, 1), (m, 0x8000), 0),
               frame((m+1, 1), (m, 0x8001), 0),
               frame(*cases[0], 0, 0x17f),
               frame((m, 0x3fff), (m, 0x7fff), 0)]
    for state in rejects:
        q = guest(state, b"\xd8\xc1")
        assert q.returncode == 3 and not q.stdout and b"unsupported guest instruction" in q.stderr, q
        assert b"retired=1 " in q.stderr, q
    print(f"FADD: {len(variants)} native x87 comparisons, {len(rejects)} scoped refusals PASS")
