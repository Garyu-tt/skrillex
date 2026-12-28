#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Offline superoptimizer: search, prove, cross-check, record.

    superopt.py windows.json rules.json [aarch64-runner]

Nothing here runs on the target or inside the translator.  A rule enters the
database only after an SMT proof over all register and flag values."""
import json
import multiprocessing
import pathlib
import random
import subprocess
import sys
import tempfile
import time

import z3

import model
import native

HERE = pathlib.Path(__file__).resolve().parent
NREG = 12


def build_search(where):
    exe = where / "search"
    subprocess.run(["cc", "-O3", "-march=native", "-Wall", "-Wextra", "-o", str(exe),
                    str(HERE / "search.c")], check=True)
    return exe


def candidates(exe, code, live, maxlen, extra=()):
    conds = max([i[8] for i in code if model.OPS[i[0]] in ("csel", "csinc")], default=-1) + 1
    head = f"{maxlen} {len(code)} {len(live)} {max(conds, 0)} {len(extra)}\n"
    head += " ".join(map(str, live)) + "\n" + "".join(" ".join(map(str, v)) + "\n" for v in extra)
    body = "".join(" ".join(str(-1 if v is None else v) for v in ins) + "\n" for ins in code)
    try:
        out = subprocess.run([str(exe)], input=head + body, capture_output=True, text=True,
                             timeout=60)
    except subprocess.TimeoutExpired:
        return None
    if out.returncode:
        return None
    result = []
    for line in out.stdout.strip().split("\n"):
        if line == "-":
            result.append([])
        elif line:
            seq = []
            for part in line.split(";"):
                v = [int(x) for x in part.split()]
                v[3], v[4] = (None if v[3] < 0 else v[3]), (None if v[4] < 0 else v[4])
                seq.append(tuple(v))
            result.append(seq)
    return result


def prove(original, replacement, live):
    """None when equivalent on every input, else a counterexample as twelve
    registers and NZCV (empty when the solver gave up)."""
    registers = {r: z3.BitVec(f"r{r}", 64) for r in range(NREG)}
    flags = tuple(z3.BitVec(f"f{k}", 1) for k in range(4))
    a, af = model.evaluate(original, registers, flags, z3)
    b, bf = model.evaluate(replacement, registers, flags, z3)
    differ = []
    for r in live:
        if r == model.FLAGS:
            differ += [x != y for x, y in zip(af, bf)]
        else:
            differ.append(a[r] != b[r])
    solver = z3.Solver()
    solver.set("timeout", 20000)
    solver.add(z3.Or(differ) if differ else z3.BoolVal(False))
    answer = solver.check()
    if answer == z3.unsat:
        return None
    if answer != z3.sat:
        return []
    found = solver.model()
    value = lambda e: found.eval(e, model_completion=True).as_long()
    return ([value(registers[r]) for r in range(NREG)]
            + [sum(value(f) << k for f, k in zip(flags, (3, 2, 1, 0)))])


def critical_path(code, live):
    ready = {}
    for ins in code:
        op, _, rd, rn, rm, _, amount, _, _ = ins
        name = model.OPS[op]
        at = max([ready.get(r, 0) for r in model.reads(ins)], default=0)
        shifted = rm is not None and amount and name not in ("mov", "csel", "csinc")
        at += 2 if name == "bfm" or shifted else 1
        for r in model.writes(ins):
            ready[r] = at
    return max([ready.get(r, 0) for r in live], default=0)


def cost(code, live):
    return (len(code), critical_path(code, live))


ROUNDS = 4


def solve(job):
    """One window: search, prove, and feed counterexamples back to the search."""
    exe, w, check = job
    code, live = [tuple(i) for i in w["code"]], w["live"]
    used = {r for i in code for r in model.reads(i) | model.writes(i)} - {model.FLAGS}
    if not live or any(r >= NREG for r in used):
        return "skipped", None, 0
    extra, refuted, tried = [], 0, set()
    for _ in range(ROUNDS):
        found = candidates(exe, code, live, min(3, len(code)) if len(code) < 4 else 2, extra)
        if found is None:
            return "skipped", None, refuted
        better = [s for s in found
                  if cost(s, live)[0] <= len(code) and cost(s, live)[1] <= critical_path(code, live)
                  and cost(s, live) != cost(code, live)]
        fresh = False
        for seq in sorted(better, key=lambda s: cost(s, live)):
            if tuple(seq) in tried:
                continue
            tried.add(tuple(seq))
            fresh = True
            started = time.time()
            counterexample = prove(code, seq, live)
            if counterexample is None:
                return "searched", (seq, round(time.time() - started, 3)), refuted
            refuted += 1
            if counterexample:
                extra.append(counterexample)
                break
        if not fresh:
            break
    return "searched", None, refuted


def cross_check(where, rules, runner, inputs=200):
    """Original against replacement on the processor itself, live values only."""
    rng = random.Random(1)
    edges = [0, 1, (1 << 64) - 1, 1 << 63, 1 << 31, 0xffffffff, 0x7fffffff]
    cases = []
    for rule in rules:
        for _ in range(inputs):
            registers = [rng.choice(edges) if rng.random() < 0.5 else rng.getrandbits(64)
                         for _ in range(NREG)]
            nzcv = rng.randrange(16)
            cases.append((rule["_code"], registers, nzcv))
            cases.append((rule["_replacement"], registers, nzcv))
    results = native.run(where, cases, runner)
    for k, rule in enumerate(rules):
        for i in range(inputs):
            a, b = results[2 * (k * inputs + i)], results[2 * (k * inputs + i) + 1]
            for r in rule["_live"]:
                same = a[1] == b[1] if r == model.FLAGS else a[0][r] == b[0][r]
                if not same:
                    raise SystemExit(f"processor disagrees: {rule['original']}")
        rule["processor_check"] = f"{inputs} random inputs agree"


def main():
    windows = json.load(open(sys.argv[1]))
    runner = sys.argv[3:]
    rules, stats = [], dict(windows=0, skipped=0, searched=0, refuted=0, proven=0)
    started = time.time()
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        exe = build_search(tmp)
        jobs = [(exe, w, None) for w in windows["windows"]]
        with multiprocessing.Pool() as pool:
            answers = pool.map(solve, jobs, chunksize=1)
        for w, (state, found, refuted) in zip(windows["windows"], answers):
            code, live = [tuple(i) for i in w["code"]], w["live"]
            stats["windows"] += 1
            stats[state] += 1
            stats["refuted"] += refuted
            if not found:
                continue
            seq, seconds = found
            stats["proven"] += 1
            rules.append({
                "original": [model.show(i) for i in code],
                "replacement": [model.show(i) for i in seq],
                "live_out": ["nzcv" if r == model.FLAGS else f"r{r}" for r in live],
                "preconditions": "straight-line code; only live_out is read afterwards",
                "proof": {"solver": "z3 " + z3.get_version_string(), "result": "unsat",
                          "seconds": seconds},
                "microarchitecture": "Cortex-A57",
                "model": {"instructions": [len(code), len(seq)],
                          "critical_path": [critical_path(code, live), critical_path(seq, live)]},
                "executed": w["count"],
                "measured_cycles": None,
                "_code": code, "_replacement": seq, "_live": live,
            })
        cross_check(tmp, rules, runner)
    stats["seconds"] = round(time.time() - started, 1)
    rules.sort(key=lambda r: -r["executed"] * (r["model"]["instructions"][0]
                                                - r["model"]["instructions"][1] + 0.1))
    json.dump({"executed_total": windows["executed"], "stats": stats, "rules": rules},
              open(sys.argv[2], "w"), indent=1)
    print(stats)


if __name__ == "__main__":
    main()
