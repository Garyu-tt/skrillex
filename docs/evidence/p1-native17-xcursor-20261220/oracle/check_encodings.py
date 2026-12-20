"""Verify GNU objdump -d -Mintel output for the AMD64 byte rotate oracle."""
from collections import Counter
import re
import sys


def expected():
    encodings = Counter()
    operands = {"al": ("", 0), "ah": ("", 4), "cl": ("", 1), "ch": ("", 5),
                "dh": ("", 6), "sil": ("40", 6), "r8b": ("41", 0)}
    for op, group in (("rol", 0), ("ror", 1)):
        for reg, (prefix, rm) in operands.items():
            modrm = 0xc0 | (group << 3) | rm
            for opcode, counts in ((0xd2, [None]), (0xd0, [None]), (0xc0, range(256))):
                for count in counts:
                    code = bytes.fromhex(prefix) + bytes([opcode, modrm])
                    if count is not None:
                        code += bytes([count])
                    encodings[f"{op}_{reg}", op, reg, code] += 1
    return encodings


def check(lines):
    seen = Counter()
    name = None
    for line in lines:
        header = re.match(r"^[0-9a-f]+ <([^>]+)>:", line)
        if header:
            name = header[1]
        fields = line.rstrip().split("\t")
        if len(fields) != 3:
            continue
        op = re.match(r"(rol|ror)\s+([^,]+),", fields[2])
        if op:
            seen[name, op[1], op[2], bytes.fromhex(fields[1])] += 1
    required = expected()
    if seen != required:
        raise ValueError(f"missing={sum((required-seen).values())} "
                         f"extra={sum((seen-required).values())}")
    return sum(seen.values())


if __name__ == "__main__":
    print(f"AMD64 byte rotate encodings PASS instructions={check(sys.stdin)}")
