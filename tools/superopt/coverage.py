#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""How much of an executed trace the database would remove, without counting any
instruction twice: rules are matched greedily, longest first.

    coverage.py words.bin weights.bin rules.json"""
import json
import struct
import sys

import extract
import model


def main():
    texts = extract.disassemble(sys.argv[1])
    with open(sys.argv[2], "rb") as f:
        weights = [w for (w,) in struct.iter_unpack("<Q", f.read())]
    rules = {}
    for rule in json.load(open(sys.argv[3]))["rules"]:
        key = (tuple(tuple(i) for i in rule["_code"]), tuple(rule["_live"]))
        fewer = len(rule["_code"]) - len(rule["_replacement"])
        measured = rule.get("measured_cycles")
        if measured and measured["saved"] <= 0.1:
            continue  # proven, but no gain on the target
        rules[key] = (fewer, measured["saved"] if measured else 0.0)
    saved = static = cycles = 0
    for i, j, parsed in extract.windows(texts, weights):
        a = i
        while a < j:
            for size in (4, 3, 2):
                if a + size > j:
                    continue
                key = model.canonical(parsed[a:a + size],
                                      extract.live_out(parsed, texts, a, a + size))
                if key in rules:
                    saved += rules[key][0] * weights[i]
                    static += rules[key][0]
                    cycles += rules[key][1] * weights[i]
                    a += size
                    break
            else:
                a += 1
    print(f"executed {sum(weights)}: {saved} fewer ({100 * saved / sum(weights):.2f}%); "
          f"static code {len(texts)}: {static} fewer ({100 * static / len(texts):.2f}%); "
          f"cycles by the microbenchmarks {cycles / 1e9:.3f}e9")


if __name__ == "__main__":
    main()
