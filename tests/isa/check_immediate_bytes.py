# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare catalog immediate widths and wire order with GNU as in three modes."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def verify(forms):
    by_id = {form["id"]: form for form in forms}
    # Instruction head bytes and source immediates are independent of the
    # importer. Values exercise the high bytes so padding cannot hide a mismatch.
    with tempfile.TemporaryDirectory() as directory:
        obj, raw = (Path(directory) / name for name in ("fixture.o", "fixture.bin"))
        for mode in (16, 32, 64):
            cases = [("xed:ddb3af822c76b8b42791b6e0", "enter $0x1234,$0x17",
                      mode, "c8", [0x1234, 0x17]),
                     ("xed:f2dfcdd356a9c8ae6853a054", "push $-7",
                      mode, "6a", [-7])]
            if mode in (32, 64):
                # GNU AT&T immediate order is reversed relative to wire order.
                cases.extend([
                    ("xed:42e563b4bc23173c0de8b984", "extrq $3,$7,%xmm1",
                     mode, "660f78c1", [7, 3]),
                    ("xed:09604643ad8f89f0062cf2df", "insertq $3,$7,%xmm1,%xmm2",
                     mode, "f20f78d1", [7, 3]),
                    ("xed:42e563b4bc23173c0de8b984", "extrq %xmm1,%xmm2",
                     mode, "660f79d1", []),
                    ("xed:09604643ad8f89f0062cf2df", "insertq %xmm1,%xmm2",
                     mode, "f20f79d1", []),
                ])
            for bits, reg in ((16, "ax"), (32, "eax"), (64, "rax")):
                if bits == 64 and mode != 64:
                    continue
                prefix = "48" if bits == 64 else ("66" if (mode == 16) != (bits == 16) else "")
                value = 0x2345 if bits == 16 else 0x12345678
                cases.append(("xed:3eca9bc104bb2460c15e4586", f"add ${value},%{reg}",
                              bits, prefix + "05", [value]))
                if bits == 64:
                    value = 0x123456789abcdef0
                cases.append(("xed:ebf56a9239ada55dd87525e9", f"mov ${value},%{reg}",
                              bits, prefix + "b8", [value]))
            # Exercise the remaining three recognized rule kinds against
            # real instructions, not just synthetic importer patterns.
            if mode != 64:
                cases.append(("xed:ad04f255b9ebe8a8450329c6", "aad $0x7d",
                              mode, "d5", [0x7d]))
            if mode in (32, 64):
                reg = "eax" if mode == 32 else "rax"
                dst = "ecx" if mode == 32 else "rcx"
                cases.append(("xed:466aa13ef0e09a768a1fc4f8",
                              f"bextr $0x12345678,%{reg},%{dst}", mode,
                              "8fea7810c8" if mode == 32 else "8feaf810c8",
                              [0x12345678]))
                cases.append(("xed:fe077b2e426d0c23ba4492b7",
                              "vblendvps %xmm5,%xmm2,%xmm1,%xmm0" if mode == 32
                              else "vblendvps %ymm9,%ymm2,%ymm1,%ymm0",
                              mode, "c4e3714ac2" if mode == 32 else "c4e3754ac2",
                              [0x50 if mode == 32 else 0x90]))
            for identity, asm, bits, head, values in cases:
                subprocess.run(["as", "--64", "-o", obj, "-"], check=True, text=True,
                               input=f".text\n.code{mode}\n{asm}\n")
                subprocess.run(["objcopy", "-O", "binary", "-j", ".text", obj, raw], check=True)
                patterns = by_id[identity]["patterns"]
                if identity == "xed:466aa13ef0e09a768a1fc4f8":
                    patterns = [p for p in patterns if "MOD=3" in p["tokens"]
                                and ("mode64" if mode == 64 else "not64") in p["tokens"]]
                elif identity == "xed:fe077b2e426d0c23ba4492b7":
                    patterns = [p for p in patterns if "MOD=3" in p["tokens"]
                                and ("VL128" if mode == 32 else "VL256") in p["tokens"]]
                elif len(patterns) > 1:
                    # EXTRQ and INSERTQ each group 0F 78 and 0F 79 under one ID.
                    opcode = "0X" + head[4:6].upper()
                    patterns = [p for p in patterns if opcode in p["literal_bytes"]]
                pattern, = patterns
                reads = pattern["explicit_immediate_reads"]
                if [r["slot"] for r in reads] != list(range(len(values))):
                    raise ValueError(f"{asm}: wrong immediate slots")
                expected = bytes.fromhex(head) + b"".join(
                    value.to_bytes(r["bits_by_operand_size"][str(bits)] // 8, "little", signed=value < 0)
                    for r, value in zip(reads, values))
                if expected != raw.read_bytes():
                    raise ValueError(f".code{mode} {asm}: catalog expects {expected.hex()}, "
                                     f"assembler produced {raw.read_bytes().hex()}")
                print(mode, asm, identity, expected.hex())


if __name__ == "__main__":
    verify(json.loads(Path(sys.argv[1]).read_bytes())["forms"])
