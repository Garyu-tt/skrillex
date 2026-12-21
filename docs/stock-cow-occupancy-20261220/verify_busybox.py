#!/usr/bin/env python3
"""Compare the offline BusyBox collector against Python on one pinned empty fixture and synthetic data."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import statistics
import struct
import subprocess
import tempfile
import cow_occupancy as cow

HERE = Path(__file__).resolve().parent
SCRIPT = HERE / "cow_occupancy_bb.sh"
BB = "3ea1250fe9c1b8f11a9e5ca133d0c1b7820d0247566787d6c91ec02a8c19c21b"
LD = "cc3e02006173e4d7c11c5d37deded8749cfe7786f71a70a5c87fa6f509714647"


def check(ok, label):
    if not ok:
        raise RuntimeError(label)


def make_map(generation, used, change=None):
    data = bytearray(200704)
    struct.pack_into("<8s3Q", data, 0, b"SKRMAP01", generation, used, 49152)
    # Spread assignments across the whole synthetic extent, including both ends in individual cases.
    for i in range(used):
        struct.pack_into("<I", data, 64 + i * 24 * 4, i+1)
    if change:
        change(data)
    data[32:64] = sha256(data).digest()
    return bytes(data)


def examples(h):
    def pair(a, b=bytes(200704)):
        return (h+a+b).ljust(405504, b"\0")
    def put(off, value):
        return lambda x: struct.pack_into("<I", x, off, value)
    a = make_map(1, 0)
    b = make_map(2, 1)
    c = make_map(3, 80)
    regular = pair(b,c)
    yield "empty", pair(a)
    yield "active_second", regular
    yield "active_first", pair(c,b)
    yield "second_only", pair(bytes(len(a)),b)
    yield "exact_duplicate", pair(b,b)
    yield "full", pair(make_map(7,2040),make_map(8,2041))
    yield "huge_generation", pair(make_map(2**64-1,2),b)
    yield "generation_gap", pair(b,make_map(4,3))
    yield "regression", pair(c,make_map(4,2))
    yield "overwritten", pair(b,make_map(3,2,lambda x: (put(64,2)(x),put(160,1)(x))))
    yield "old_fallback", pair(b,c[:64]+bytes(len(c)-64))
    yield "conflict_count", pair(b,make_map(2,2))
    yield "conflict_position", pair(b,make_map(2,1,lambda x:(put(64,0)(x),put(196668,1)(x))))
    yield "unassigned", pair(make_map(4,2,put(64,0)))
    yield "duplicate", pair(make_map(4,2,put(160,1)))
    yield "out_of_range", pair(make_map(4,2,put(64,3)))
    yield "out_of_range_high", pair(make_map(4,2,put(64,2**32-1)))
    yield "wrong_count", pair(make_map(4,2,put(24,7)))
    yield "used_high", pair(make_map(4,2,put(20,1)))
    yield "bad_generation", pair(make_map(0,0))
    yield "over_capacity", pair(make_map(3,2042))
    yield "bad_magic", pair(make_map(4,2,put(0,0)))
    yield "bad_map_padding", pair(make_map(4,2,put(196672,1)))
    yield "bad_prefix_padding", regular[:-1]+b"x"
    yield "bad_header", b"x"+regular[1:]
    yield "too_short", regular[:-1]
    yield "too_long", regular+b"\0"
    yield "empty_copies", pair(bytes(len(a)))


def execute(bb, loader, mode, path, timing=False):
    # No applet can be resolved through PATH, even when running ash on another libc.
    env = {"LC_ALL":"C", "BB_EXE":str(bb), "BB_LOADER":str(loader),
           "PATH":"/nonexistent", "TMPDIR":str(HERE)}
    host = [str(loader),str(bb)]
    cmd = host+["sh",str(SCRIPT),mode,str(path)]
    if timing:
        cmd = host+["time","-f","timing %e %U %S %M"] + cmd
    proc = subprocess.run(cmd, check=False, capture_output=True, timeout=8, env=env,
                          stdin=subprocess.DEVNULL, cwd=HERE)
    check(len(proc.stdout)<512, "unexpected stdout")
    if timing:
        m = re.fullmatch(rb"timing ([0-9.]+) ([0-9.]+) ([0-9.]+) (\d+)\n",proc.stderr)
        check(m is not None, "time format")
        measurement = [round(1000*float(m[i])) for i in (1,2,3)]+[int(m[4])]
    else:
        check(proc.stderr==b"", "unexpected stderr")
        measurement = None
    if proc.returncode:
        check(proc.returncode==1 and proc.stdout==b'{"error":"metadata rejected"}\n',"failure status")
        return None, measurement
    return json.loads(proc.stdout), measurement


def run(args):
    bb,ld = args.bb.resolve(), args.loader.resolve()
    check(sha256(bb.read_bytes()).hexdigest()==BB and sha256(ld.read_bytes()).hexdigest()==LD,
          "unpinned tools")
    fixture = args.fresh.absolute()
    check(fixture.name=="new-stock.cow" and not fixture.is_symlink(),"fixture name")
    expected = cow.read_local(fixture,"empty_fixture")["prefix"]
    with fixture.open("rb",buffering=0) as src:
        h = src.read(192)
    cow.layout(h)
    check(execute(bb,ld,"empty_fixture",fixture)[0]==expected,"fixture")
    n_ok = n_bad = 0
    bench = {}
    with tempfile.TemporaryDirectory(dir=HERE,prefix="synthetic-") as tmp:
        path = Path(tmp)/"artificial.prefix"
        for label, data in examples(h):
            try:
                want = cow.inspect(data)
            except ValueError:
                want = None
            path.write_bytes(data)
            got,_ = execute(bb,ld,"prefix",path)
            check(got==want, label)
            if got is None:
                n_bad += 1
            else:
                n_ok += 1
            if label in ("empty","full"):
                times = []
                for i in range(args.repeats):
                    got,t = execute(bb,ld,"prefix",path,timing=True)
                    check(got==want,"timed case")
                    times.append(t)
                bench[label] = {
                    "n":len(times),
                    "wall_ms_min_median_max":summary([t[0] for t in times]),
                    "cpu_ms_min_median_max":summary([t[1]+t[2] for t in times]),
                    "maxrss_kib_peak_reported":max(t[3] for t in times)
                }
        # The script never accepts a wrong input mode, even for the allowed fixture.
        check(execute(bb,ld,"prefix",fixture)[0] is None,"full as prefix")
        check(execute(bb,ld,"empty_fixture",path)[0] is None,"prefix as full")
    return {"busybox_sha256":BB, "loader_sha256":LD,
            "reader_sha256":sha256(SCRIPT.read_bytes()).hexdigest(),
            "fixture":expected, "synthetic_agreed_valid":n_ok, "synthetic_agreed_rejected":n_bad,
            "wrong_size_modes_rejected":2, "timings_amd64_wsl":bench}


def summary(a):
    return [min(a),statistics.median(a),max(a)]


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bb",type=Path,required=True)
    parser.add_argument("--loader",type=Path,required=True)
    parser.add_argument("--fresh",type=Path,required=True)
    parser.add_argument("--repeats",type=int,choices=(1,3,5),default=3)
    try:
        print(json.dumps(run(parser.parse_args()),sort_keys=True,indent=2))
    except RuntimeError as err:
        raise SystemExit("Failed comparison: "+str(err)) from None
    except Exception as err:
        raise SystemExit("Failed local verification: "+type(err).__name__) from None
