#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Aggregate actually dispatched QEMU instructions by exact encoding."""
import argparse
import collections
import csv
from pathlib import Path

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("trace", type=Path)
    p.add_argument("serial", type=Path)
    p.add_argument("output", type=Path)
    args = p.parse_args()
    with args.trace.open() as f:
        meta = dict(f.readline().removeprefix("# ").strip().split("=", 1) for _ in range(3))
        forms = collections.defaultdict(lambda: [0, 2**64, ""])
        total = 0
        for row in csv.DictReader(f, delimiter="\t"):
            hits, first = int(row["hits"]), int(row["first_dispatch"])
            key = row["bytes"]
            if not 1 <= len(bytes.fromhex(key)) <= 15 or hits < 1 or first < 1:
                raise ValueError("invalid instruction record")
            total += hits
            r = forms[key]
            r[0] += hits
            if first < r[1]:
                r[1], r[2] = first, row["pc"]
    marker = b"SKRILLEX_INIT_OK" in args.serial.read_bytes().replace(b"\r", b"").splitlines()
    count = int(meta["dispatched_before_init"])
    complete = marker and meta["init_entry_seen"] == "1" and meta["overflow"] == "0" and total == count
    with args.output.open("w") as f:
        f.write("first_dispatch\thits\tfirst_pc\tbytes\n")
        for key, (hits, first, pc) in sorted(forms.items(), key=lambda item: item[1][1]):
            f.write(f"{first}\t{hits}\t{pc}\t{key}\n")
    print(f"dispatch_count={count} covered_dispatches={total} unique_encodings={len(forms)} init_marker={marker} complete={complete}")
    return 0 if complete else 1

if __name__ == "__main__":
    raise SystemExit(main())
