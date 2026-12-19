#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Static placement pressure on pinned G02 ELF code. No guest execution."""

import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess

from cache_probe import fold10, mixed, original, patterns, require

CPIO = "4b73e7e01cb10f5cb97404595df34eda785f2cd8ed673e85ed40cfae93b465b3"
MUSL = "cc3e02006173e4d7c11c5d37deded8749cfe7786f71a70a5c87fa6f509714647"
FINGERPRINT = "7c9f7082a473df87b0bd4d08381ed8734fcc150118350733ef9dac656042f802"
XORG = {
    "Xorg": "f90b527b655f1cd38311e42360e3131d6b034ddac14129427063a9f1c1c6a705",
    "modesetting_drv.so": "134469c79c4db6fac706906878f9ee6da3404cf3d4e3fc68bf9d25cb0a7ebde7",
    "libglamoregl.so": "404127fbf1c686b60f8218177b873fba8d110b284c7d84fd8fed5e4a1e276f39",
}
WINDOW = 1024
SLOTS = 1536
MUSL_OFFSET = 0x1DAA0
MUSL_BIAS = 0x7EC46D754AA0 - MUSL_OFFSET
BIASES = (0, 0x555555554000, 0x7F0040000000, MUSL_BIAS)


def digest(raw):
    return hashlib.sha256(raw).hexdigest()


def musl_from_g02(raw):
    require(digest(raw) == CPIO, "expected the pinned G02 cpio")
    # File location in exactly this newc archive. No extraction to disk.
    start = 1092544
    require(raw[start - 26:start - 2] == b"lib/ld-musl-x86_64.so.1\0", "wrong cpio member")
    elf = raw[start:start + 670312]
    require(digest(elf) == MUSL, "musl changed")
    require(digest(elf[MUSL_OFFSET:MUSL_OFFSET + 15]) == FINGERPRINT, "MOVD mismatch")
    phoff = struct.unpack_from("<Q", elf, 32)[0]
    stride, count = struct.unpack_from("<HH", elf, 54)
    for i in range(count):
        kind, flags, offset, va, _, size = struct.unpack_from("<IIQQQQ", elf, phoff + i * stride)
        if (kind == 1 and flags & 1 and offset == va and offset <= MUSL_OFFSET
                and MUSL_OFFSET + 15 <= offset + size):
            return elf
    raise ValueError("G02 musl code has no matching PT_LOAD")


def leaders(lines):
    """Conservative candidate list, limited to GNU objdump instruction addresses."""
    instruction = re.compile(r"^\s*([0-9a-f]+):\s+(.+)$")
    symbol = re.compile(r"^([0-9a-f]+) <.*>:$")
    direct = re.compile(r"^([0-9a-f]+)(?:\s|$)")
    seen, starts = set(), set()
    fallthrough = True
    for line in lines:
        m = instruction.match(line)
        if not m:
            label = symbol.match(line)
            if label:
                starts.add(int(label[1], 16))
            continue
        pc = int(m[1], 16)
        seen.add(pc)
        parts = m[2].split(None, 2)
        if parts[0] in ("bnd", "notrack", "rep", "repz", "repnz") and len(parts) > 1:
            parts = parts[1:]
        op = parts[0]
        if fallthrough or op == "endbr64":
            starts.add(pc)
        branch = op.startswith(("j", "call", "loop"))
        fallthrough = branch and op not in ("jmp", "jmpq")
        if branch and len(parts) > 1:
            target = direct.match(parts[1])
            if target:
                starts.add(int(target[1], 16))
    return len(seen), sorted(seen & starts)


def disassemble(raw):
    require(raw[:6] == b"\x7fELF\x02\x01" and raw[16:20] == b"\x03\x00\x3e\x00",
            "expected ET_DYN ELF64 AMD64")
    with os.fdopen(os.memfd_create("g02-elf"), "wb") as stream:
        stream.write(raw)
        stream.flush()
        fd = stream.fileno()
        args = ["objdump", "-d", "--no-show-raw-insn", "-j", ".text", f"/proc/self/fd/{fd}"]
        with subprocess.Popen(args, stdout=subprocess.PIPE, text=True, pass_fds=(fd,),
                              env={**os.environ, "LC_ALL": "C"}) as proc:
            result = leaders(proc.stdout)
            require(proc.wait() == 0, "objdump failed")
    require(len(result[1]) >= WINDOW, "insufficient decoded code")
    return result


def excess(indices, ways):
    return sum(max(0, n - ways) for n in Counter(indices).values())


def skew_pressure(edges):
    """Two independent banks, each one slot per index. First-fit and optimum.

    Each PC is an edge between its two allowed slots. A connected component
    can place min(edges, vertices) tags: orient a spanning tree away from
    its root, using one more edge to cover that root if a cycle exists.
    Parallel edges are legal. No relocation cost is modeled.
    """
    parent, vertex, count, filled = {}, Counter(), Counter(), set()

    def root(x):
        parent.setdefault(x, x)
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    for u, v in edges:
        if u not in filled:
            filled.add(u)
        elif v not in filled:
            filled.add(v)
        a, b = root(u), root(v)
        parent[a] = b
    for x in parent:
        vertex[root(x)] += 1
    for u, _ in edges:
        count[root(u)] += 1
    opt = sum(max(0, n - vertex[k]) for k, n in count.items())
    return len(edges) - len(filled), opt


def window_pressure(pcs):
    require(len(set(pcs)) == len(pcs), "expected distinct addresses")
    result = {}
    for index in (original, mixed, fold10):
        hashes = [index(pc) for pc in pcs]
        for ways in (2, 4, 8):
            sets = SLOTS // ways
            result[f"{index.__name__}_{ways}"] = excess((h % sets for h in hashes), ways)
    sets = SLOTS // 2
    edges = [(original(pc) % sets, sets + fold10(pc) % sets) for pc in pcs]
    result["skew_first_fit"], result["skew_optimum"] = skew_pressure(edges)
    return result


def analyze(raw):
    n, pcs = disassemble(raw)
    windows = len(pcs) // WINDOW
    rows = []
    for bias in BIASES:
        for i in range(windows):
            rows.append(window_pressure([bias + pc for pc in pcs[i * WINDOW:(i + 1) * WINDOW]]))
    return {
        "sha256": digest(raw),
        "instructions": n,
        "candidate_starts": len(pcs),
        "little_endian_u64_starts_sha256": digest(struct.pack(f"<{len(pcs)}Q", *pcs)),
        "windows_per_bias": windows,
        "unscored_tail": len(pcs) % WINDOW,
        "excess_tags": {
            key: {
                "by_bias": [sum(r[key] for r in rows[i:i + windows])
                            for i in range(0, len(rows), windows)],
                "mean_pct": round(100 * sum(r[key] for r in rows) / (len(rows) * WINDOW), 4),
                "max_per_window": max(r[key] for r in rows),
            } for key in rows[0]
        },
    }


def report(folder):
    root = folder / "original-xorg-attribution-01"
    out = {
        "scope": "Static ELF placement only. No execution, hit rate or speedup measured.",
        "objdump": subprocess.check_output(["objdump", "--version"], text=True).splitlines()[0],
        "slots": SLOTS, "window": WINDOW, "biases": [hex(x) for x in BIASES],
        "elf": {},
        "synthetic_excess_tags": {name: window_pressure(pcs) for name, pcs in patterns().items()},
    }
    for name, expected in XORG.items():
        raw = (root / name).read_bytes()
        require(digest(raw) == expected, f"unexpected {name} digest")
        out["elf"][name] = analyze(raw)
    raw = (folder / "initramfs-p1-stock-gpu-g02-diag.cpio").read_bytes()
    out["elf"]["ld-musl-x86_64.so.1"] = analyze(musl_from_g02(raw))
    return out


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path, help="p1-g02-prep-2645-01 directory")
    args = parser.parse_args()
    print(json.dumps(report(args.folder), indent=2))
