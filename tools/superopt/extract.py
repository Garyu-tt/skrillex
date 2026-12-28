#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Cut a dump of executed translated code into straight-line windows.

The dump is two files: the instruction words, and one 64-bit execution count per
word.  A window is a run of register-to-register instructions that model.py
knows, executed equally often.  Its live-out set is every register it writes that
is not certainly overwritten before being read: the scan forward stops at the
first branch, and everything not yet overwritten there counts as live."""
import collections
import json
import struct
import subprocess
import sys

import model


def disassemble(path):
    out = subprocess.run(["aarch64-linux-gnu-objdump", "-b", "binary", "-m", "aarch64",
                          "-D", path], capture_output=True, text=True, check=True).stdout
    return [line.split("\t", 2)[2].split("//")[0].strip().replace("\t", " ")
            for line in out.split("\n") if line.count("\t") >= 2]


def windows(texts, weights):
    parsed = [model.parse(t) for t in texts]
    i = 0
    while i < len(texts):
        if parsed[i] is None or not weights[i]:
            i += 1
            continue
        j = i
        while j < len(texts) and parsed[j] is not None and weights[j] == weights[i]:
            j += 1
        yield i, j, parsed
        i = j


def live_out(parsed, texts, i, j):
    written = set()
    for ins in parsed[i:j]:
        written |= model.writes(ins)
    pending, live = set(written), set()
    k = j
    while k < len(texts) and pending:
        ins = parsed[k]
        if ins is not None:
            reads, kills = model.reads(ins), model.writes(ins)
        else:
            reads, kills = model.foreign(texts[k])
            if reads is None:  # a branch, or something unknown: give up
                break
        live |= pending & reads
        pending -= reads | kills
        k += 1
    return live | pending


def main():
    words, weights_path, top = sys.argv[1], sys.argv[2], int(sys.argv[3])
    texts = disassemble(words)
    with open(weights_path, "rb") as f:
        weights = [w for (w,) in struct.iter_unpack("<Q", f.read())]
    total = sum(weights)
    found = collections.Counter()
    covered = 0
    for i, j, parsed in windows(texts, weights):
        covered += (j - i) * weights[i]
        # Slide short windows over the run: a rule is local.
        for size in (2, 3, 4):
            for a in range(i, j - size + 1):
                key = model.canonical(parsed[a:a + size], live_out(parsed, texts, a, a + size))
                if key:
                    found[key] += weights[i]
    ranked = sorted(found.items(), key=lambda kv: -kv[1] * len(kv[0][0]))[:top]
    json.dump({"executed": total, "in_runs": covered,
               "windows": [{"code": list(code), "live": list(live), "count": count}
                           for (code, live), count in ranked]}, sys.stdout, indent=1)


if __name__ == "__main__":
    main()
