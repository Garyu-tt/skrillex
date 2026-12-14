# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare catalog immediate widths and wire order with GNU as in three modes."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


# Deliberately independent of xed_model: equal-width rules can have different
# meanings, and the assembler fixtures cover only a small catalog subset.
_DIRECT_READS = {
    "UIMM8()": (0, (8, 8, 8)), "UIMM8_1()": (1, (8, 8, 8)),
    "SIMM8()": (0, (8, 8, 8)), "SE_IMM8()": (0, (8, 8, 8)),
    "UIMM16()": (0, (16, 16, 16)), "UIMM32()": (0, (32, 32, 32)),
    "UIMMv()": (0, (16, 32, 64)), "SIMMz()": (0, (16, 32, 32)),
}


def validate_read_provenance(forms):
    """Check source-rule identity and exact layouts of every encoding alternative."""
    for form in forms:
        for index, pattern in enumerate(form["patterns"]):
            expected = [token for token in pattern["raw"].split() if token in _DIRECT_READS]
            reads = pattern["explicit_immediate_reads"]
            if (not isinstance(reads, list)
                    or any(not isinstance(read, dict) for read in reads)
                    or [read.get("rule") for read in reads] != expected):
                raise ValueError(f"{form['id']} alternative {index}: wrong immediate source rules")
            for rule, read in zip(expected, reads):
                slot, sizes = _DIRECT_READS[rule]
                widths = read.get("bits_by_operand_size")
                expected_widths = dict(zip(("16", "32", "64"), sizes))
                if (type(read.get("slot")) is not int or read["slot"] != slot
                        or not isinstance(widths, dict)
                        or any(type(width) is not int for width in widths.values())
                        or widths != expected_widths):
                    raise ValueError(f"{form['id']} alternative {index}: wrong immediate layout for {rule}")


def encode_immediate(value, read, bits):
    width = read["bits_by_operand_size"][str(bits)]
    if type(width) is not int or width not in (8, 16, 32, 64):
        raise ValueError(f"invalid encoded immediate width: {width!r}")
    return value.to_bytes(width // 8, "little", signed=value < 0)


def verify(forms):
    validate_read_provenance(forms)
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
                # Exercise a set high bit in every encoded immediate width:
                # negative ADD uses a sign-extended imm32 in 64-bit mode,
                # while MOV with a high unsigned bit needs the full width.
                negative = -0x2345 if bits == 16 else -0x12345678
                high = {16: 0xfedc, 32: 0xfedcba98, 64: 0xfedcba9876543210}[bits]
                cases.append(("xed:3eca9bc104bb2460c15e4586", f"add ${negative},%{reg}",
                              bits, prefix + "05", [negative]))
                cases.append(("xed:ebf56a9239ada55dd87525e9", f"mov ${high},%{reg}",
                              bits, prefix + "b8", [high]))
            for identity, asm, bits, head, values in cases:
                subprocess.run(["as", "--64", "-o", obj, "-"], check=True, text=True,
                               input=f".text\n.code{mode}\n{asm}\n")
                subprocess.run(["objcopy", "-O", "binary", "-j", ".text", obj, raw], check=True)
                patterns = by_id[identity]["patterns"]
                if len(patterns) > 1:
                    # EXTRQ and INSERTQ each group 0F 78 and 0F 79 under one ID.
                    opcode = "0X" + head[4:6].upper()
                    patterns = [p for p in patterns if opcode in p["literal_bytes"]]
                pattern, = patterns
                reads = pattern["explicit_immediate_reads"]
                if [r["slot"] for r in reads] != list(range(len(values))):
                    raise ValueError(f"{asm}: wrong immediate slots")
                expected = bytes.fromhex(head) + b"".join(
                    encode_immediate(value, r, bits)
                    for r, value in zip(reads, values))
                if expected != raw.read_bytes():
                    raise ValueError(f".code{mode} {asm}: catalog expects {expected.hex()}, "
                                     f"assembler produced {raw.read_bytes().hex()}")
                print(mode, asm, identity, expected.hex())


if __name__ == "__main__":
    verify(json.loads(Path(sys.argv[1]).read_bytes())["forms"])
