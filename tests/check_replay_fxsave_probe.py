#!/usr/bin/env python3
import pathlib
import subprocess
import sys
import tempfile
from linux_replay_cli import image

# Set OSFXSR, initialize known x87 state, and save to aligned guest RAM.
setup = bytes.fromhex("b8 b0 06 00 00 0f 22 e0 db e3")
with tempfile.TemporaryDirectory() as tmp:
    base = pathlib.Path(tmp)
    kernel, src, oracle = (base/n for n in ("guest", "oracle.c", "oracle"))
    cmd = sys.argv[1:] + [str(kernel), "-", "32", "10000", "reference"]
    def guest(code):
        p=image()
        p[3072:3072+len(code)]=code
        kernel.write_bytes(p)
        return subprocess.run(cmd,capture_output=True,timeout=30)

    cases = [bytes.fromhex("d9 e8 d9 ee d9 e0") * depth for depth in range(5)]
    cases.append(bytes.fromhex("d9 ee d9 e8 d9 c9"))
    def h(b): return ",".join(map(str,b))
    src.write_text("#include <stdio.h>\n#include <stdint.h>\nint main(void){_Alignas(16) unsigned char save[512];\n" +
        "\n".join('__asm__ volatile("fninit; ldmxcsr %1; ' +
                   '; '.join(f"pxor %%xmm{i}, %%xmm{i}" for i in range(16)) + '; ' +
                   (f'.byte {h(code)}; ' if code else '') + 'fxsave %0" : "=m"(save) : '
                   '"m"((uint32_t){0x1f80}):"memory"); fwrite(save,1,416,stdout);'
                   for code in cases) + '\nreturn 0;}')
    subprocess.run(["cc",str(src),"-o",str(oracle)],check=True)
    native=subprocess.check_output([str(oracle)])
    # Do not treat host-specific pointer fields, reserved bytes, or MXCSR_MASK
    # as an oracle for the virtual CPU. Compare live ST data and reset XMM.
    def subset(data):
        top=(int.from_bytes(data[2:4],"little")>>11)&7
        return data[:5],data[24:28],tuple(data[32+16*i:42+16*i] for i in range(8)
             if data[4] & (1<<((top+i)&7))),data[160:416]
    for i,code in enumerate(cases):
        q=guest(setup+code+bytes.fromhex(
            "bf 00 00 20 00 0f ae 07 89 fe ba f8 03 00 00 b9 a0 01 00 00 "
            "8a 06 ee ff c6 ff c9 75 f7 f4"))
        assert q.returncode==3 and b"guest halted" in q.stderr and len(q.stdout)==416,q
        assert subset(q.stdout)==subset(native[i*416:(i+1)*416]),(i,q.stdout.hex())
        assert q.stdout[28:32]==bytes.fromhex("bf ff 00 00")
    for target,msg in ((0x200001,b"unsupported guest instruction"),(0x40000000,b"memory")):
        q=guest(setup+b"\xbf"+target.to_bytes(4,"little")+bytes.fromhex("0f ae 07 f4"))
        assert q.returncode==3 and not q.stdout and msg in q.stderr,q
    print("FXSAVE probe: 6 native layout comparisons, misaligned/unmapped refusals PASS")
