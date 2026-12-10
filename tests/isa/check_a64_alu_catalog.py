# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the scalar emitter to separately assembled words and pinned A64 forms."""
import json
from pathlib import Path
import sys

FAMILIES = {"ADD": "addsub_shift", "SUB": "addsub_shift", "AND": "log_shift",
            "ORR": "log_shift", "EOR": "log_shift"}


def cases():
    for width, register in ((32, "w"), (64, "x")):
        for mnemonic, group in FAMILIES.items():
            yield (f"{mnemonic}_{width}_{group}",
                   f"{mnemonic.lower()} {register}3, {register}1, {register}2")


def verify(catalog, emitted, assembled):
    if emitted != assembled or len(emitted) != 4 * len(list(cases())):
        raise ValueError("emitter bytes differ from the Cortex-A57 assembler oracle")
    seen_ids = set()
    evidence = []
    for index, (name, _) in enumerate(cases()):
        row, = (r for r in catalog["forms"] if r["path"][-1] == name)
        fixed = row.get("fixed_bits")
        if not isinstance(fixed, dict):
            raise ValueError(f"{name}: incompatible profile or fixed bits")
        mask, value = fixed.get("mask"), fixed.get("value")
        word = int.from_bytes(emitted[index * 4:index * 4 + 4], "little")
        if (type(mask) is not int or type(value) is not int
                or not 0 < mask <= 0xffffffff or not 0 <= value <= 0xffffffff
                or value & ~mask or word & mask != value
                or row.get("target_state") != "unclassified"):
            raise ValueError(f"{name}: incompatible profile or fixed bits")
        form_id = row.get("id")
        if not isinstance(form_id, str) or not form_id.strip() or form_id in seen_ids:
            raise ValueError(f"{name}: missing, invalid or duplicate form ID")
        seen_ids.add(form_id)
        evidence.append(f"{form_id} {name} {word:08x}")
    for line in evidence:
        print(line)


if __name__ == "__main__":
    if sys.argv[1:] == ["--assembly"]:
        print(".text", *(line for _, line in cases()), sep="\n")
    else:
        catalog, emitted, assembled = map(Path, sys.argv[1:])
        verify(json.loads(catalog.read_bytes()), emitted.read_bytes(), assembled.read_bytes())
