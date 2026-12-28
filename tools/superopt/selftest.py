#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Three statements of the same instructions must agree on random inputs: the SMT
semantics (model.py), the search filter (search.c) and an AArch64 processor, or
qemu where there is none.

    selftest.py [instructions] [inputs] [aarch64-runner]"""
import pathlib
import random
import shutil
import subprocess
import sys
import tempfile

import z3

import model
import native
import superopt

NREG = superopt.NREG
EDGES = [0, 1, 2, (1 << 64) - 1, 1 << 63, 1 << 31, 0xffffffff, 0x7fffffff, 0x80000000,
         0x7fffffffffffffff, 0xff, 0x8000]


def random_instruction(rng):
    sf = rng.choice((32, 64))
    reg = lambda: rng.choice(list(range(NREG)) + [model.ZR])
    rd = rng.randrange(NREG)
    op = rng.choice(model.OPS)
    if op == "mov":
        if rng.random() < 0.5:
            return model.make(op, sf, rd, imm=rng.choice((0, 1, 0xffff, 0xa080, 0x5fa9)))
        return model.make(op, sf, rd, rm=reg())
    if op == "movk":
        return model.make(op, sf, rd, rn=rd, amount=rng.randrange(0, sf, 16),
                          imm=rng.randrange(1 << 16))
    if op in ("add", "sub", "adds", "subs", "and", "orr", "eor", "bic", "ands"):
        out = rng.choice((rd, model.ZR)) if op in ("adds", "subs", "ands") else rd
        if op != "bic" and rng.random() < 0.4:
            imm = rng.choice((0, 1, 7, 0x3c7)) if op[:3] in ("add", "sub") else \
                rng.choice((1, 7, 0xfff, 0xff, 3))
            if op in ("add", "adds", "sub", "subs"):
                return model.make(op, sf, out, rn=rng.randrange(NREG), imm=imm)
            return model.make(op, sf, out, rn=rng.randrange(NREG), imm=imm)
        shift = rng.randrange(3)
        amount = rng.choice((0, 0, 1, 4, 16, sf - 1))
        return model.make(op, sf, out, rn=reg(), rm=reg(), shift=shift, amount=amount)
    if op in ("ubfm", "sbfm", "bfm"):
        return model.make(op, sf, rd, rn=reg(), amount=rng.randrange(sf), imm=rng.randrange(sf))
    return model.make(op, sf, rd, rn=reg(), rm=reg(), cond=rng.randrange(14))


def by_model(cases):
    out = []
    for ins, registers, nzcv in cases:
        regs = {r: z3.BitVecVal(v, 64) for r, v in enumerate(registers)}
        flags = tuple(z3.BitVecVal(nzcv >> k & 1, 1) for k in (3, 2, 1, 0))
        regs, flags = model.evaluate([ins], regs, flags, z3)
        value = lambda e: z3.simplify(e).as_long()
        out.append(([value(regs[r]) for r in range(NREG)],
                    sum(value(f) << k for f, k in zip(flags, (3, 2, 1, 0)))))
    return out


def by_filter(exe, cases):
    text = "".join(" ".join(str(-1 if v is None else v) for v in ins) + " "
                   + " ".join(map(str, registers)) + f" {nzcv}\n"
                   for ins, registers, nzcv in cases)
    lines = subprocess.run([str(exe), "--eval"], input=text, capture_output=True, text=True,
                           check=True).stdout.split("\n")
    out = []
    for line in lines[:len(cases)]:
        v = [int(x) for x in line.split()]
        out.append((v[:NREG], v[NREG]))
    return out


def main():
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 3000
    inputs = int(sys.argv[2]) if len(sys.argv) > 2 else 4
    runner = sys.argv[3:]
    rng = random.Random(20261228)
    cases = []
    for _ in range(count):
        ins = random_instruction(rng)
        for _ in range(inputs):
            registers = [rng.choice(EDGES) if rng.random() < 0.5 else rng.getrandbits(64)
                         for _ in range(NREG)]
            cases.append((ins, registers, rng.randrange(16)))
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        exe = superopt.build_search(tmp)
        answers = {"model": by_model(cases), "filter": by_filter(exe, cases),
                   "processor": native.run(tmp, [([i], r, f) for i, r, f in cases], runner)}
    bad = 0
    for k, (ins, registers, nzcv) in enumerate(cases):
        got = {name: a[k] for name, a in answers.items()}
        if len({(tuple(r), f) for r, f in got.values()}) > 1:
            bad += 1
            if bad <= 8:
                differ = {name: ([hex(r[i]) for i in range(NREG)
                                  if len({g[0][i] for g in got.values()}) > 1], f)
                          for name, (r, f) in got.items()}
                print(model.show(ins), "nzcv", nzcv, differ)
    print(f"{len(cases)} cases, {bad} disagreements")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
