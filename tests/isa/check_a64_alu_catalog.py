# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the scalar emitter to separately assembled words and pinned A64 forms."""
from itertools import chain
import json
import math
import os
import stat
import re
from pathlib import Path
import sys

# Bound the variable-length catalog before JSON parsing; allow substantial inventory growth.
MAX_CATALOG_BYTES = 64 * 1024 * 1024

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
            # Do not amplify an arbitrarily large input key into CI diagnostics.
            label = repr(key) if len(key) <= 64 else f"<key omitted; {len(key)} characters>"
            raise ValueError(f"duplicate catalog JSON member: {label}")
        result[key] = value
    return result


def reject_json_constant(token):
    raise ValueError(f"invalid catalog JSON constant: {token}")


def parse_finite_float(token):
    value = float(token)
    if not math.isfinite(value):
        raise ValueError("catalog JSON number exceeds finite float range")
    return value


def read_fixture_bytes(path):
    # Reject special files and detect ordinary replacement/mutation during the read.
    before = path.stat()
    if not stat.S_ISREG(before.st_mode):
        raise ValueError("expected a regular ALU fixture file")
    flags = os.O_RDONLY | getattr(os, "O_BINARY", 0) | getattr(os, "O_NONBLOCK", 0)
    fd = os.open(path, flags)
    try:
        opened = os.fstat(fd)
        if not stat.S_ISREG(opened.st_mode):
            raise ValueError("expected a regular ALU fixture file")
        def metadata(info):
            return (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns)
        if metadata(before) != metadata(opened):
            raise ValueError("ALU fixture changed during read")
        limit = 4 * len(list(cases())) + 1
        with os.fdopen(fd, "rb", closefd=False) as stream:
            data = stream.read(limit)
        after = os.fstat(fd)
        if (len(data) != min(opened.st_size, limit) or metadata(opened) != metadata(after)
                or metadata(opened) != metadata(path.stat())):
            raise ValueError("ALU fixture changed during read")
        return data
    finally:
        os.close(fd)


def read_catalog_text(path):
    # The catalog is variable length, but must be a regular file like the binaries.
    before = path.stat()
    if not stat.S_ISREG(before.st_mode):
        raise ValueError("expected a regular ALU catalog file")
    flags = os.O_RDONLY | getattr(os, "O_BINARY", 0) | getattr(os, "O_NONBLOCK", 0)
    fd = os.open(path, flags)
    try:
        opened = os.fstat(fd)
        if not stat.S_ISREG(opened.st_mode):
            raise ValueError("expected a regular ALU catalog file")
        def metadata(info):
            return (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns)
        if metadata(before) != metadata(opened):
            raise ValueError("ALU catalog changed during read")
        if opened.st_size > MAX_CATALOG_BYTES:
            raise ValueError("ALU catalog exceeds byte limit")
        with os.fdopen(fd, "rb", closefd=False) as stream:
            # Read one byte past the observed size to detect growth without
            # allocating the full catalog budget for every small input.
            data = stream.read(opened.st_size + 1)
        if len(data) > MAX_CATALOG_BYTES:
            raise ValueError("ALU catalog exceeds byte limit")
        after = os.fstat(fd)
        if (len(data) != opened.st_size or metadata(opened) != metadata(after)
                or metadata(opened) != metadata(path.stat())):
            raise ValueError("ALU catalog changed during read")
        return data.decode("utf-8")
    finally:
        os.close(fd)


def require_unicode_scalars(value):
    # Strict byte decoding does not reject escaped lone UTF-16 surrogates.
    # Keep one iterator per nesting level, not one pending entry per sibling.
    pending = [iter((value,))]
    while pending:
        try:
            item = next(pending[-1])
        except StopIteration:
            pending.pop()
            continue
        if isinstance(item, str):
            if any(0xd800 <= ord(char) <= 0xdfff for char in item):
                raise ValueError("invalid catalog Unicode string")
        elif isinstance(item, dict):
            pending.append(chain(reversed(item.values()), reversed(item)))
        elif isinstance(item, list):
            pending.append(reversed(item))


def verify(catalog, emitted, assembled):
    if emitted != assembled or len(emitted) != 4 * len(list(cases())):
        raise ValueError("emitter bytes differ from the Cortex-A57 assembler oracle")
    if not isinstance(catalog, dict) or not isinstance(catalog.get("forms"), list):
        raise ValueError("invalid forms catalog")
    # The importer declares its total count. Minimal synthetic catalogs may
    # omit the header, but a declared count must match the complete row list.
    if "schema_version" in catalog or "entry_count" in catalog:
        count = catalog.get("entry_count")
        if type(count) is not int or count != len(catalog["forms"]):
            raise ValueError("invalid catalog entry count")
    # Only the ten fixture names need a lookup entry. Keep validating all IDs.
    selected_names = {name for name, _ in cases()}
    by_name = {}
    seen_ids = set()
    for index, row in enumerate(catalog["forms"]):
        path = row.get("path") if isinstance(row, dict) else None
        if (not isinstance(path, list) or len(path) < 2 or path[0] != "A64"
                or any(not isinstance(part, str) or not part.strip()
                       or re.search(r"[\ud800-\udfff]", part) for part in path)):
            raise ValueError(f"form {index}: invalid path")
        form_id = row.get("id")
        if not isinstance(form_id, str) or not re.fullmatch(r"a64:[0-9a-f]{24}", form_id) or form_id in seen_ids:
            label = path[-1] if len(path[-1]) <= 64 and path[-1].isprintable() else f"form {index}"
            raise ValueError(f"{label}: missing, invalid or duplicate form ID")
        seen_ids.add(form_id)
        name = path[-1]
        if name in selected_names:
            by_name[name] = None if name in by_name else row
    # Preserve contextual form diagnostics above; refuse malformed metadata before evidence.
    require_unicode_scalars(catalog)
    evidence = []
    for index, (name, _) in enumerate(cases()):
        row = by_name.get(name)
        if row is None:
            raise ValueError(f"{name}: expected exactly one catalog form")
        fixed = row.get("fixed_bits")
        if not isinstance(fixed, dict):
            raise ValueError(f"{name}: incompatible profile or fixed bits")
        mask, value = fixed.get("mask"), fixed.get("value")
        word = int.from_bytes(emitted[index * 4:index * 4 + 4], "little")
        # These ten fixtures are specifically Rd=3, Rn=1, Rm=2, LSL #0.
        # Check the fixed word independently of the imported form and assembler bytes.
        mnemonic, width, _ = name.split("_", 2)
        opcode = {"ADD": 0x0b000000, "SUB": 0x4b000000, "AND": 0x0a000000,
                  "ORR": 0x2a000000, "EOR": 0x4a000000}[mnemonic]
        expected_word = opcode | (int(width == "64") << 31) | (2 << 16) | (1 << 5) | 3
        if word != expected_word:
            raise ValueError(f"{name}: unexpected fixed ALU fixture word")
        if (type(mask) is not int or type(value) is not int
                or not 0 < mask <= 0xffffffff or not 0 <= value <= 0xffffffff
                # Both shifted-register families fix sf/opcode (31:24) and bit 21.
                or mask & 0xff200000 != 0xff200000
                or value & ~mask or word & mask != value
                or row.get("target_state") != "unclassified"):
            raise ValueError(f"{name}: incompatible profile or fixed bits")
        form_id = row["id"]
        evidence.append(f"{form_id} {name} {word:08x}")
    print("\n".join(evidence))


if __name__ == "__main__":
    if sys.argv[1:] == ["--assembly"]:
        print(".text", *(line for _, line in cases()), sep="\n")
    elif len(sys.argv) == 4 and "--assembly" not in sys.argv[1:]:
        catalog, emitted, assembled = map(Path, sys.argv[1:])
        try:
            verify(json.loads(read_catalog_text(catalog), object_pairs_hook=unique_json_object, parse_constant=reject_json_constant, parse_float=parse_finite_float), read_fixture_bytes(emitted), read_fixture_bytes(assembled))
        except (OSError, ValueError, RecursionError) as exc:
            print(f"{type(exc).__name__}: {exc}", file=sys.stderr)
            sys.exit(1)
    else:
        print("Usage: check_a64_alu_catalog.py --assembly | CATALOG EMITTED ASSEMBLED", file=sys.stderr)
        sys.exit(2)
