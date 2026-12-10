# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the scalar emitter to separately assembled words and pinned A64 forms."""
import json
import math
import re
from pathlib import Path
import sys

FAMILIES = {"ADD": "addsub_shift", "SUB": "addsub_shift", "AND": "log_shift",
            "ORR": "log_shift", "EOR": "log_shift"}


def cases():
    for width, register in ((32, "w"), (64, "x")):
        for mnemonic, group in FAMILIES.items():
            yield (f"{mnemonic}_{width}_{group}",
                   f"{mnemonic.lower()} {register}3, {register}1, {register}2")


def unique_json_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate catalog JSON member: {key!r}")
        result[key] = value
    return result


def reject_json_constant(token):
    raise ValueError(f"non-standard catalog JSON constant: {token}")


def parse_finite_float(token):
    value = float(token)
    if not math.isfinite(value):
        raise ValueError("catalog JSON number exceeds finite float range")
    return value


def require_unicode_scalars(value):
    """Reject unpaired escaped surrogates in keys and values throughout JSON."""
    pending = [value]
    while pending:
        item = pending.pop()
        if isinstance(item, str):
            if re.search(r"[\ud800-\udfff]", item):
                raise ValueError("catalog JSON contains an unpaired surrogate")
        elif isinstance(item, dict):
            pending.extend(item.keys())
            pending.extend(item.values())
        elif isinstance(item, list):
            pending.extend(item)
    return value


def verify(catalog, emitted, assembled):
    if emitted != assembled or len(emitted) != 4 * len(list(cases())):
        raise ValueError("emitter bytes differ from the Cortex-A57 assembler oracle")
    if not isinstance(catalog, dict) or not isinstance(catalog.get("forms"), list):
        raise ValueError("invalid forms catalog")
    by_name = {}
    selected_names = {name for name, _ in cases()}
    unselected_ids = set()
    for index, row in enumerate(catalog["forms"]):
        path = row.get("path") if isinstance(row, dict) else None
        if (not isinstance(path, list) or not path
                or any(not isinstance(part, str) or not part.strip() for part in path)):
            raise ValueError(f"form {index}: invalid path")
        by_name.setdefault(path[-1], []).append(row)
        form_id = row.get("id")
        if path[-1] not in selected_names and isinstance(form_id, str):
            unselected_ids.add(form_id)
    seen_ids = set()
    evidence = []
    for index, (name, _) in enumerate(cases()):
        matches = by_name.get(name, [])
        if len(matches) != 1:
            raise ValueError(f"{name}: expected exactly one catalog form")
        row = matches[0]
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
        if not isinstance(form_id, str) or not re.fullmatch(r"a64:[0-9a-f]{24}", form_id) or form_id in seen_ids or form_id in unselected_ids:
            raise ValueError(f"{name}: missing, invalid or duplicate form ID")
        seen_ids.add(form_id)
        evidence.append(f"{form_id} {name} {word:08x}")
    print("\n".join(evidence))


if __name__ == "__main__":
    if sys.argv[1:] == ["--assembly"]:
        print(".text", *(line for _, line in cases()), sep="\n")
    else:
        catalog, emitted, assembled = map(Path, sys.argv[1:])
        verify(require_unicode_scalars(json.loads(catalog.read_bytes().decode("utf-8"), object_pairs_hook=unique_json_object,
                           parse_constant=reject_json_constant, parse_float=parse_finite_float)), emitted.read_bytes(), assembled.read_bytes())
