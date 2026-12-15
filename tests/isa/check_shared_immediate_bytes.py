# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the VBLENDVPS register selector's shared immediate byte against GNU as."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from check_immediate_bytes import TOOL_TIMEOUT_SECONDS, encode_immediate


# Pinned XED datafiles/avx/avx-isa.txt groups four alternatives under this ID.
FORM_ID = "xed:fe077b2e426d0c23ba4492b7"


def verify(forms):
    matches = [form for form in forms if form["id"] == FORM_ID]
    if len(matches) != 1:
        raise ValueError("expected exactly one VBLENDVPS form")
    patterns = matches[0]["patterns"]
    reads = {}
    for pattern in patterns:
        mod = tuple(pattern["modrm_domains"]["MOD"])
        vl = pattern["explicit_xed_vl"]
        key = (vl, mod)
        if (type(vl) is not int or vl not in (0, 1) or mod not in ((0, 1, 2), (3,))
                or key in reads or pattern["literal_bytes"] != ["0X4A"]
                or pattern["explicit_xed_map"] != 3 or pattern["encoded_pp"] != 1
                or pattern["explicit_xed_w"] != 0):
            raise ValueError("unexpected VBLENDVPS alternative")
        fields = pattern["explicit_immediate_reads"]
        if (len(fields) != 1 or fields[0].get("rule") != "SE_IMM8()"
                or type(fields[0].get("slot")) is not int or fields[0]["slot"] != 0):
            raise ValueError("expected one shared immediate byte")
        read = fields[0]
        if any(encode_immediate(0x70, read, bits) != b"\x70" for bits in (16, 32, 64)):
            raise ValueError("shared immediate must consume exactly one byte")
        reads[key] = read
    if len(reads) != 4:
        raise ValueError("missing VBLENDVPS alternative")

    prepared = []
    for mode, count, base in ((32, 8, "eax"), (64, 16, "rax")):
        cases = []
        for vl, reg in ((0, "xmm"), (1, "ymm")):
            for mod, source, modrm in (((3,), f"%{reg}2", 0xc2), ((0, 1, 2), f"(%{base})", 0)):
                for selector in range(count):
                    asm = f"vblendvps %{reg}{selector},{source},%{reg}1,%{reg}0"
                    head = bytes((0xc4, 0xe3, 0x71 | (vl << 2), 0x4a, modrm))
                    tail = encode_immediate(selector << 4, reads[(vl, mod)], 32)
                    cases.append((asm, head + tail))
        prepared.append((mode, cases))
    with tempfile.TemporaryDirectory() as directory:
        for mode, cases in prepared:
            obj, raw = (Path(directory) / f"fixture-{mode}.{ext}" for ext in ("o", "bin"))
            source = f".text\n.code{mode}\n" + "\n".join(asm for asm, _ in cases) + "\n"
            subprocess.run(["as", "--64", "-o", obj, "-"], input=source, text=True,
                           check=True, timeout=TOOL_TIMEOUT_SECONDS)
            if obj.is_symlink() or not obj.is_file():
                raise ValueError("invalid assembler output")
            subprocess.run(["objcopy", "-O", "binary", "-j", ".text", obj, raw],
                           check=True, timeout=TOOL_TIMEOUT_SECONDS)
            if raw.is_symlink() or not raw.is_file():
                raise ValueError("invalid objcopy output")
            expected = b"".join(word for _, word in cases)
            with raw.open("rb") as stream:
                actual = stream.read(len(expected) + 1)
            if actual != expected:
                raise ValueError(f".code{mode}: VBLENDVPS selector byte mismatch")
    for mode, cases in prepared:
        print(f".code{mode}: {len(cases)} VBLENDVPS selector comparisons passed ({FORM_ID})")


if __name__ == "__main__":
    verify(json.loads(Path(sys.argv[1]).read_bytes())["forms"])
