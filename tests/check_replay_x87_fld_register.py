#!/usr/bin/env python3
import pathlib
import subprocess
import sys
import tempfile

from linux_replay_cli import image

# This native oracle and its comparison deliberately exclude saved pointers.
# C0/C2/C3 are undefined by FLD; compare only defined status bits.
with tempfile.TemporaryDirectory() as tmp:
    base = pathlib.Path(tmp)
    kernel = base / "kernel"
    asm = base / "oracle.c"
    oracle = base / "oracle"
    command = sys.argv[1:] + [str(kernel), "-", "32", "1000", "reference"]
    cases = []
    for depth in (2, 4, 6):
        for i in range(depth):
            for shift in range(8):
                cases.append((depth, i, shift))
    tail = bytes.fromhex("bf 00 00 20 00 dd 37 89 fe ba f8 03 00 00 b9 6c 00 00 00 8a 06 ee ff c6 ff c9 75 f7 f4")
    def guest(code):
        program = image()
        program[3072:3072 + len(code)] = code
        kernel.write_bytes(program)
        return subprocess.run(command, capture_output=True, timeout=30)

    # Layout of FRSTOR input in the synthetic image: 108 bytes at entry + 512.
    variants = []
    for depth, i, initial_top in cases:
        setup = (bytes.fromhex("d9 e8") + bytes.fromhex("d9 ee d9 e0")) * 4
        if depth != 8:
            setup = setup[:depth // 2 * 6]
        op = bytes((0xd9, 0xc0 + i))
        state = bytearray(bytes.fromhex("7f03ffff 0000ffff ffffffff") + bytes(96))
        state[5] = initial_top << 3
        variants.append((bytes(state), setup + op))
    def hexlist(b): return ",".join(map(str, b))
    asm.write_text("#include <stdio.h>\nint main(void){unsigned char out[108];\n" +
        "\n".join(
            '{unsigned char in[108]={' + hexlist(state) + '}; ' +
            '__asm__ volatile("frstor %1; .byte ' + hexlist(code) +
            '; fnsave %0" : "=m"(out) : "m"(in) : "memory"); fwrite(out,1,108,stdout);}'
            for state, code in variants) + '\nreturn 0;}')
    subprocess.run(["cc", str(asm), "-o", str(oracle)], check=True)
    native = subprocess.check_output([str(oracle)])
    def normalized(frame, depth):
        status = int.from_bytes(frame[4:6], "little") & ~0x4500
        return frame[:2], status, frame[8:10], frame[28:28+10*depth]
    for n, (state, code) in enumerate(variants):
        # FRSTOR RIP+disp32, followed by the register load and a serial dump.
        blob = bytes.fromhex("dd 25 fa 01 00 00") + code + tail
        q = guest(blob.ljust(512, b"\x90") + state)
        assert q.returncode == 3 and b"guest halted" in q.stderr and len(q.stdout) == 108, q
        depth, i, top = cases[n]
        assert normalized(q.stdout, depth + 1) == normalized(native[n*108:(n+1)*108], depth + 1), (depth,i,top,q.stdout.hex())
    for code, retired in (("db e3 d9 c0 f4", 1), ("db e3 d9 e8 d9 c1 f4", 2), ("db e3 " + "d9 e8 " * 8 + "d9 c0 f4", 9), ("db e3 d9 e8 d9 c7 f4", 2)):
        q = guest(bytes.fromhex(code))
        assert q.returncode == 3 and not q.stdout and b"unsupported guest instruction" in q.stderr
        assert f"retired={retired} ".encode() in q.stderr, q
    print(f"FLD ST(i): {len(cases)} native x87 comparisons, 4 empty/full-stack refusals PASS")
