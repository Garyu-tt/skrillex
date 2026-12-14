# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare XED prefix selectors with VEX, EVEX and AMD XOP assembler bytes."""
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
                    # Extended r/m operands require the three-byte VEX prefix.
                    for extended in ((False, True) if family == "vex" else (False,)):
                        source = ("(%r8)" if extended else "(%rax)") if memory else f"%{register}{10 if extended else 2}"
                        asm = f"{{{family}}} {name} {source}, %{register}1, %{register}0"
                        prefix = 0x62 if family == "evex" else (0xc4 if extended else 0xc5)
                        yield asm, marker, name.upper(), packed, memory, prefix, widths.index(register), 0x58, None

    # VEX.0F3A opcodes 16 and 22 distinguish dword/qword using only W.
    for op, opcode in (("vpextr", 0x16), ("vpinsr", 0x22)):
        for size, reg, expected_w in (("d", "%r9d", 0), ("q", "%r9", 1)):
            for memory in (False, True):
                operand = "(%r8)" if memory else reg
                args = f"%xmm1, {operand}" if op == "vpextr" else f"{operand}, %xmm1, %xmm0"
                name = op + size
                yield (f"{{vex}} {name} $1, {args}", "VV1", name.upper(),
                       False, memory, 0xc4, 0, opcode, expected_w)

    for memory in (False, True):
        source = "(%r8)" if memory else "%xmm2"
        yield (f"vprotb $1, {source}, %xmm1", "XOPV", "VPROTB",
               False, memory, 0x8f, 0, 0xc0, None)
        yield (f"vfrczps {source}, %xmm1", "XOPV", "VFRCZPS",
               True, memory, 0x8f, 0, 0x80, None)
        for suffix, reg in (("l", "%r9d"), ("q", "%r9")):
            source = "(%r8)" if memory else reg
            yield (f"bextr{suffix} $257, {source}, {reg}", "XOPV", "BEXTR_XOP",
                   False, memory, 0x8f, 0, 0x10, None)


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
    for index, (asm, marker, name, packed, memory, prefix, expected_vl, opcode, expected_w) in enumerate(cases):
        word = blob[16 * index:16 * (index + 1)]
        if word[0] != prefix:
            raise ValueError(f"{asm}: expected prefix {prefix:02x}, got {word[0]:02x}")
        if marker == "EVV" and word[0] == 0x62:
            opcode_map = word[1] & 7
            w = word[2] >> 7
            pp, vl, opcode_index = word[2] & 3, (word[3] >> 5) & 3, 4
        elif marker in ("VV1", "XOPV"):
            opcode_map = 1 if prefix == 0xc5 else word[1] & 31
            opcode_index = 2 if prefix == 0xc5 else 3
            payload = word[opcode_index - 1]
            w = 0 if prefix == 0xc5 else payload >> 7
            pp, vl = payload & 3, (payload >> 2) & 1
        else:
            raise ValueError(f"{asm}: unexpected prefix")
        if expected_w is not None and (word[1] & 31 != 3 or w != expected_w):
            raise ValueError(f"{asm}: expected 0F3A map and W={expected_w}")
        # XOP's physical W is significant even when the XED pattern omits
        # an explicit W alias. These fixtures have no SIB or displacement.
        if marker == "XOPV":
            expected_map = {"VPROTB": 8, "VFRCZPS": 9, "BEXTR_XOP": 10}[name]
            physical_w = int(name == "BEXTR_XOP" and asm.startswith("bextrq "))
            if opcode_map != expected_map or w != physical_w:
                raise ValueError(f"{asm}: expected XOP map {expected_map} and W={physical_w}")
            immediate = {"VPROTB": b"\x01", "BEXTR_XOP": b"\x01\x01\x00\x00"}.get(name, b"")
            if word[opcode_index + 2:opcode_index + 2 + len(immediate)] != immediate:
                raise ValueError(f"{asm}: unexpected XOP immediate")
            # The fixtures use xmm1/xmm2 or r9/r9, and (%r8) for memory.
            # Check the inverted register extensions, unused vvvv and exact
            # ModRM independently of the catalog's register/memory domain.
            bextr = name == "BEXTR_XOP"
            expected_rxb = 2 if bextr else (6 if memory else 7)
            expected_modrm = 0x08 if memory else (0xc9 if bextr else 0xca)
            if (word[1] >> 5 != expected_rxb or word[2] & 0x78 != 0x78
                    or word[opcode_index + 1] != expected_modrm):
                raise ValueError(f"{asm}: unexpected XOP operand selectors")
        modrm = word[opcode_index + 1]
        if word[opcode_index] != opcode or (modrm >> 6 != 3) != memory:
            raise ValueError(f"{asm}: unexpected opcode or operand")
        # Select the expected source form independently of imported pp / VL.
        if vl != expected_vl:
            raise ValueError(f"{asm}: unexpected encoded vector length {vl}")
        suffix = ("VL128", "VL256", "VL512")[expected_vl]
        rows = [(form["id"], p) for form in forms if form["iclass"] == name
                for p in form["patterns"] if marker in p["tokens"]
                and f"0X{opcode:02X}" in p["literal_bytes"]
                and (modrm >> 6) in p["modrm_domains"]["MOD"]
                and (not packed or suffix in p["tokens"])
                and "not64" not in p["tokens"] and "BCRC=1" not in p["tokens"]]
        if not rows or any(p["explicit_xed_map"] != opcode_map or
                           p["explicit_xed_w"] not in (None, w) or p["encoded_pp"] != pp or
                           (expected_w is not None and p["explicit_xed_w"] != expected_w) or
                           (packed and p["explicit_xed_vl"] != vl) for _, p in rows):
            raise ValueError(f"{asm}: catalog selectors disagree with {word.hex()}")
        print(asm, *(identity for identity, _ in rows))


if __name__ == "__main__":
    verify(json.loads(Path(sys.argv[1]).read_bytes())["forms"])
