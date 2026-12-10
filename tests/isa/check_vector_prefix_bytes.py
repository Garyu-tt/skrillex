# SPDX-License-Identifier: GPL-3.0-or-later
"""Check ADD-family prefix metadata against GNU as VEX and EVEX bytes."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def vectors():
    for family, marker in (("vex", "VV1"), ("evex", "EVV")):
        for name in ("vaddps", "vaddpd", "vaddss", "vaddsd"):
            packed = name in ("vaddps", "vaddpd")
            widths = ("xmm", "ymm", "zmm") if packed else ("xmm",)
            for register in widths:
                if family == "vex" and register == "zmm":
                    continue
                for memory in (False, True):
                    # Extended r/m or base forces VEX3 instead of VEX2.
                    for extended in ((False, True) if family == "vex" else (False,)):
                        source = ("(%r8)" if extended else "(%rax)") if memory else f"%{register}{8 if extended else 2}"
                        asm = f"{{{family}}} {name} {source}, %{register}1, %{register}0"
                        expected_prefix = 0x62 if family == "evex" else (0xc4 if extended else 0xc5)
                        yield asm, marker, name.upper(), packed, memory, expected_prefix


def verify(forms):
    cases = list(vectors())
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        assembly = ".text\n" + "".join(asm + "\n.balign 16,0\n" for asm, *_ in cases)
        subprocess.run(["as", "--64", "-o", root / "oracle.o", "-"], input=assembly,
                       text=True, check=True)
        subprocess.run(["objcopy", "-O", "binary", "-j", ".text", root / "oracle.o",
                        root / "oracle.bin"], check=True)
        blob = (root / "oracle.bin").read_bytes()
    if len(blob) != 16 * len(cases):
        raise ValueError("unexpected assembler case alignment")
    for index, (asm, marker, name, packed, memory, expected_prefix) in enumerate(cases):
        word = blob[16 * index:16 * (index + 1)]
        if word[0] != expected_prefix:
            raise ValueError(f"{asm}: expected prefix {expected_prefix:#x}, got {word[0]:#x}")
        if marker == "EVV" and word[0] == 0x62:
            pp, vl, opcode_index = word[2] & 3, (word[3] >> 5) & 3, 4
        elif marker == "VV1" and word[0] in (0xc4, 0xc5):
            opcode_index = 3 if word[0] == 0xc4 else 2
            payload = word[opcode_index - 1]
            pp, vl = payload & 3, (payload >> 2) & 1
        else:
            raise ValueError(f"{asm}: unexpected prefix")
        modrm = word[opcode_index + 1]
        if word[opcode_index] != 0x58 or (modrm >> 6 != 3) != memory:
            raise ValueError(f"{asm}: unexpected opcode or operand")
        # Select the expected source form independently of imported pp / VL.
        suffix = ("VL128", "VL256", "VL512")[vl]
        rows = [(form["id"], p) for form in forms if form["iclass"] == name
                for p in form["patterns"] if marker in p["tokens"]
                and (modrm >> 6) in p["modrm_domains"]["MOD"]
                and (not packed or suffix in p["tokens"])
                and "BCRC=1" not in p["tokens"]]
        if not rows or any(p["encoded_pp"] != pp or
                           (packed and p["explicit_xed_vl"] != vl) for _, p in rows):
            raise ValueError(f"{asm}: catalog selectors disagree with {word.hex()}")
        print(asm, *(identity for identity, _ in rows))


if __name__ == "__main__":
    verify(json.loads(Path(sys.argv[1]).read_bytes())["forms"])
