#!/usr/bin/env python3
import pathlib
import struct
import subprocess
import sys
import tempfile

from linux_replay_cli import image

values = (0, 0xffff, 0xf080, 0x1000, 0x0080, 0x033f, 0x137f, 0x35f, 0x127f, 0x47f, 0x87f, 0xc7f)
cases = [(cw, sw) for cw in values for sw in (0, 0x20, 1, 0x15)]
head = bytes.fromhex("dd 25 fa 01 00 00 d9 2d 60 02 00 00")
tail = bytes.fromhex("bf 00 00 20 00 d9 3f dd 7f 02 89 fe ba f8 03 00 00 b9 04 00 00 00 "
                     "8a 06 ee ff c6 ff c9 75 f7 f4")
with tempfile.TemporaryDirectory() as tmp:
    base = pathlib.Path(tmp)
    kernel, asm, oracle = (base / n for n in ("kernel", "oracle.c", "oracle"))
    cmd = sys.argv[1:] + [str(kernel), "-", "32", "1000", "reference"]
    def guest(code):
        program = image()
        program[3072:3072 + len(code)] = code
        kernel.write_bytes(program)
        return subprocess.run(cmd, capture_output=True, timeout=30)

    def data(value, sw):
        state = bytearray(bytes.fromhex("7f03ffff 0000ffff ffffffff") + bytes(96))
        struct.pack_into("<H", state, 4, sw)
        return state + struct.pack("<H", value)

    asm.write_text("#include <stdio.h>\nint main(void){unsigned short out[2];\n" +
        "\n".join('{unsigned char in[108]={' + ",".join(map(str, data(value, sw)[:108])) +
            '}; unsigned short cw=' + str(value) + ';' +
            '__asm__ volatile("frstor %2; fldcw %3; fnstcw %0; fnstsw %1; fnclex; fninit" '
            ': "=m"(out[0]),"=m"(out[1]) : "m"(in),"m"(cw) : "memory"); fwrite(out,1,4,stdout);}'
            for value, sw in cases) + '\nreturn 0;}')
    subprocess.run(["cc", str(asm), "-o", str(oracle)], check=True)
    native = subprocess.check_output([str(oracle)])
    for i,(value, sw) in enumerate(cases):
        q = guest((head + tail).ljust(512, b"\x90") + data(value, sw))
        assert q.returncode == 3 and b"guest halted" in q.stderr, q
        assert q.stdout == native[i*4:(i+1)*4], (hex(value), hex(sw), q.stdout.hex(), native[i*4:(i+1)*4].hex())
    # Creating a pending exception by unmasking PE prevents a subsequent waiting load.
    q = guest((head + head[6:] + tail).ljust(512, b"\x90") + data(0x35f, 0x20))
    assert q.returncode == 3 and b"unsupported guest instruction" in q.stderr and b"retired=2 " in q.stderr, q
    # Outside the guest's RAM, the load fails before retirement.
    q = guest(bytes.fromhex("db e3 be 00 00 00 40 d9 2e f4"))
    assert q.returncode == 3 and b"retired=2 " in q.stderr and not q.stdout, q
    print(f"FLDCW: {len(cases)} native CW/SW comparisons, 2 refusals PASS")
