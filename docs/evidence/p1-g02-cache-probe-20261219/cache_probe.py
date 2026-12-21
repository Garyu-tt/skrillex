#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reproduce the G02 measurements and separate PC-only cache experiments."""

import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import sys

G02 = "b59c99c560095f31d66d7c2709643fa7c4d700576448b4ac476d93e2b956cf3d"
MASK = (1 << 64) - 1
ARENA = 8 * 1024 * 1024
ENTRY = 1096
FALLBACK = 64 * 1024


def require(condition, detail):
    if not condition:
        raise ValueError(detail)


def original(pc):
    return (pc >> 1) ^ (pc >> 7)


def mixed(pc):
    """Same unsigned 64-bit mixing function as the deb6b286 experiment."""
    x = ((pc ^ (pc >> 33)) * 0xFF51AFD7ED558CCD) & MASK
    x = ((x ^ (x >> 33)) * 0xC4CEB9FE1A85EC53) & MASK
    return x ^ (x >> 33)


def fold10(pc):
    """Fold all ten-bit groups with three shift/XOR pairs."""
    x = pc ^ (pc >> 40)
    x ^= x >> 20
    return x ^ (x >> 10)


def model(pcs, slots, ways, mix, rounds=8):
    """LRU with immutable PC tags only. No timing, page walks or lifting."""
    require(slots > 0 and ways > 0 and slots % ways == 0, "bad geometry")
    require(pcs and rounds > 1, "empty model")
    sets = slots // ways
    tags = [[] for _ in range(sets)]
    # sets divides slots, so (h % slots) % sets == h % sets.
    indexed = [(pc, mix(pc) % sets) for pc in pcs]
    occupancy = Counter(index for _, index in set(indexed))
    misses = [0] * rounds
    for r in range(rounds):
        for pc, index in indexed:
            row = tags[index]
            if pc in row:
                row.remove(pc)
            else:
                misses[r] += 1
                if len(row) == ways:
                    row.pop(0)
            row.append(pc)
    return {
        "sets_used": len(occupancy),
        "peak_distinct_per_set": max(occupancy.values()),
        "excess_distinct_tags": sum(max(0, n - ways) for n in occupancy.values()),
        "first_misses": misses[0],
        "warm_misses": sum(misses[1:]),
        "warm_pct": round(100 * sum(misses[1:]) / ((rounds - 1) * len(pcs)), 4),
    }


def patterns():
    base = 0x00007F0040000000
    i = range(1024)
    return {
        "aligned16": [base + 16 * j for j in i],
        "page4K_same_offset": [base + 4096 * j + 0x128 for j in i],
        "page4K_varied_offset": [base + 4096 * j + 16 * ((j * 71) % 256) for j in i],
        "region4G_alias": [base + (j // 256) * 2**32 + 16 * (j % 256) for j in i],
        "stride2M": [base + 2**21 * j + 0x128 for j in i],
        "capacity3072": [base + 16 * j for j in range(3072)],
    }


def compare(pcs):
    result = {}
    for slots, ways in [(1536, 2), (1536, 4), (1536, 8), (1984, 2)]:
        for mix in (original, mixed, fold10):
            result[f"{mix.__name__}_{slots}x{ways}"] = model(pcs, slots, ways, mix)
    result["lru_1536"] = model(pcs, 1536, 1536, original)
    return result


def layout(*banks):
    """Two-way tables. Code and overflow precede all entries and victim bytes."""
    for n, size in banks:
        require(n > 0 and not n % 2 and size > 0 and not size % 64, "bad bank")
    total = FALLBACK + sum(n * (size + ENTRY) + n // 2 for n, size in banks)
    require(total <= ARENA, "layout exceeds 8 MiB")
    return {"banks_slots_and_bytes": list(banks), "total": total, "spare": ARENA - total}


def physical(raw):
    require(hashlib.sha256(raw).hexdigest() == G02, "expected the pinned closed G02 log")
    progress, runtime, cache, sizes, totals = [], [], [], [], []
    for line in raw.decode("utf-8").splitlines():
        if line.startswith(("runtime-stats ", "fixed-cache-stats ", "progress ")):
            row = dict(t.split("=", 1) for t in line.split()[1:])
            if line.startswith("progress "):
                progress.append(row)
            elif line.startswith("runtime-stats "):
                runtime.append(row)
            else:
                cache.append({k: int(v) for k, v in row.items()})
        elif line.startswith("native syncs="):
            match = re.fullmatch(r"native syncs=(\d+) last_size=(\d+)", line)
            require(match and int(match[1]) == (len(sizes) + 1) * 10000, "sync gap")
            size = int(match[2])
            require(0 < size <= FALLBACK and size % 4 == 0, "invalid emit size")
            sizes.append(size)
        elif line.startswith("native replay total syncs="):
            totals.append(int(line.split("=")[1]))
    require(len(cache) == len(runtime) == len(progress) + 1 == 710, "row counts")
    cumulative = []
    for i, (rt, c) in enumerate(zip(runtime, cache)):
        require(c["version"] == 2 and c["overflow"] == 0 and rt["clock-valid"] == "1"
                and rt["accounting-fault"] == rt["counter-overflow"] == "0"
                and rt["mode"] == "native" and rt["results"] == rt["calls"], "invalid stats")
        require(all(int(rt[k]) == c[k] for k in ("final", "retired", "calls"))
                and c["final"] == int(i == len(progress)), "unpaired counters")
        if not c["final"]:
            require(all(rt[k] == progress[i][k] for k in ("retired", "calls", "rip")),
                    "unpaired progress")
        require(c["lookups"] == c["hit_prefix"] + c["hit_full"] + c["misses"]
                and c["misses"] == sum(c[k] for k in c if k.startswith("miss_"))
                and c["emit_attempts"] == c["emit_success"] + c["emit_failures"]
                and c["emitter_calls"] == c["emit_attempts"] + c["overflow_retries"],
                "broken counter partition")
        d = {k: v for k, v in c.items() if k not in ("version", "final", "overflow")}
        d.update(ns=int(rt["elapsed-ns"]), hits_executed=int(rt["cache-hits"]),
                 native_blocks=int(rt["native-blocks"]))
        if i:
            require(all(v >= cumulative[-1][k] for k, v in d.items())
                    and d["ns"] > cumulative[-1]["ns"], "counter regression")
        cumulative.append(d)

    last = cumulative[-1]
    require(totals == [last["emit_success"]] and totals[0] // 10000 == len(sizes),
            "G02 sync accounting")
    sizes.sort()
    pcs = [int(p["rip"], 16) for p in progress]
    windows = []
    for lo, hi in zip((0, 177, 355, 532), (177, 355, 532, 710)):
        end = cumulative[hi - 1]
        start = cumulative[lo - 1] if lo else Counter()
        delta = {k: v - start[k] for k, v in end.items()}
        windows.append({
            "end_retired": end["retired"],
            "retired": delta["retired"],
            "elapsed_ns": delta["ns"],
            "instructions_per_sec": round(delta["retired"] * 1e9 / delta["ns"]),
            "lookups": delta["lookups"],
            "misses": delta["misses"],
            "miss_pct": round(100 * delta["misses"] / delta["lookups"], 4),
            "emitter_calls_per_sec": round(delta["emitter_calls"] * 1e9 / delta["ns"]),
            "overflow_retries": delta["overflow_retries"],
        })
    return {
        "log_sha256": G02, "paired_rows": len(cache), "progress_rows": len(pcs),
        "distinct_progress_rips": len(set(pcs)), "cumulative": last,
        "total_syncs": totals[0], "consecutive_windows": windows,
        "full_fetches_without_lookup": last["full_fetches"] - last["hit_full"] - last["misses"],
        "sync_size_samples": {
            "step": 10000, "count": len(sizes), "max": sizes[-1],
            "p50_lower": sizes[(len(sizes) - 1) // 2],
            "above_bytes": {str(limit): sum(v > limit for v in sizes)
                            for limit in (1024, 2048, 3072, 4096, 8192, 9216)},
        },
    }, pcs


def report(raw=None):
    out = {
        "layouts_only": {
            "current": layout((1536, 4096)),
            "short": layout((1984, 3072)),
            "split": layout((1920, 3072), (32, 8192)),
        },
        "model_scope": "PC-only LRU, 8 synthetic passes. No CPU timing or speedup estimate.",
        "synthetic": {name: compare(seq) for name, seq in patterns().items()},
    }
    if raw is not None:
        out["g02_counters"], pcs = physical(raw)
        out["synthetic_repeat_of_sparse_progress_rips"] = compare(pcs)
    return out


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runner", nargs="?", type=Path, help="pinned G02 runner.log")
    args = parser.parse_args()
    try:
        json.dump(report(args.runner.read_bytes() if args.runner else None),
                  sys.stdout, indent=2)
        print()
    except (OSError, ValueError) as error:
        parser.error(str(error))
