#!/usr/bin/env python3
"""Verify preserved loader spans; optionally compare the complete original ELF."""
import argparse
import hashlib
import json
from pathlib import Path
import re

p = argparse.ArgumentParser()
p.add_argument("--original-loader", type=Path)
a = p.parse_args()
here = Path(__file__).resolve().parent
root = here.parents[2]
m = json.loads((here / "fixture-spans.json").read_text())
header = (root / "tests/fixtures/p1_ubuntu_cpu_init.h").read_bytes()
assert hashlib.sha256(header).hexdigest() == m["header_sha256"]
original = a.original_loader.read_bytes() if a.original_loader else None
if original is not None:
    assert len(original) == m["loader_bytes"]
    assert hashlib.sha256(original).hexdigest() == m["loader_sha256"]
for s in m["spans"]:
    match = re.search(rb"stock_cpu_" + s["name"].encode() + rb"\[\] = \{([^}]+)\};", header)
    assert match
    b = bytes(int(x, 16) for x in re.findall(rb"0x([0-9a-f]{2})", match[1]))
    assert len(b) == s["size"] and hashlib.sha256(b).hexdigest() == s["sha256"]
    if original is not None:
        offset = s["file_offset"]
        assert b == original[offset:offset + s["size"]]
if original is not None:
    for start, end in m["original_zero_ranges"]:
        assert not any(original[start:end])
print(json.dumps({"spans": len(m["spans"]), "original_instruction_bytes": sum(s["size"] for s in m["spans"]),
                  "original_elf_compared": original is not None, "result": "PASS"}))
