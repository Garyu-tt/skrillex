#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare two- and four-way dense fixed cache components, never a guest boot."""
import argparse
from pathlib import Path
import resource
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "docs/evidence/p1-g02-cache-probe-20261219"))
from cache_probe import model, original, patterns, physical
from static_elf_probe import XORG, digest, disassemble

CORE = ("usir block_cache x64_lift x64_run machine x64_mmu x64_lapic "
        "x64_interrupt x64_syscall x64_cpuid aarch64_emit native_code").split()
FLAGS = ["-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wpedantic",
         "-D_GNU_SOURCE", "-UNDEBUG", "-ffunction-sections", "-fdata-sections",
         "-I" + str(ROOT / "include"), "-I" + str(ROOT / "source"),
         "-include", ROOT / "tests/x64_native_fixed_cache_config.h"]
ARM = ["-mcpu=cortex-a57", "-mno-outline-atomics", "-mgeneral-regs-only",
       "-mstrict-align", "-ffreestanding", "-fno-builtin"]
EMIT = "-Wl,--wrap=skr_aarch64_emit_machine"
SPAN = "-Wl,--wrap=skr_machine_ram_span"
ARENA = ROOT / "tests/x64_native_fixed_cache_arena.c"


def run(args, cwd, **options):
    return subprocess.run(args, cwd=cwd, timeout=90, check=True, **options)


def compare(binary, sequences, ways, cwd):
    for name, pcs in sequences.items():
        expected = model(pcs, 1536, ways, original)
        total = expected["first_misses"] + expected["warm_misses"]
        rows = "".join(f"{p:x}\n" for p in pcs) * 8
        out = run([binary, "--pcs"], cwd, input=rows, text=True, capture_output=True)
        if out.stdout != f"{len(pcs) * 8} {total}\n":
            raise RuntimeError(f"{name}: mismatch with LRU model")
        print(f"metadata-only {name} ways={ways} accesses={len(pcs)*8} "
              f"misses={total} warm_misses={expected['warm_misses']} PASS", flush=True)


def gate(cwd, args):
    sequences = patterns()
    if args.g02_log:
        _, sequences["repeated-sparse-rips"] = physical(args.g02_log.read_bytes())
    if args.xorg:
        image = args.xorg.read_bytes()
        if digest(image) != XORG["Xorg"]:
            raise ValueError("unexpected Xorg ELF")
        _, starts = disassemble(image)
        sequences["first-1024-static-xorg"] = starts[:1024]
    dense = "-DSKR_X64_FIXED_CACHE_DENSE=1"
    two = "-DSKR_X64_FIXED_CACHE_2WAY=1"
    four = "-DSKR_X64_FIXED_CACHE_4WAY=1"
    for invalid in ([dense, two, four], [four], [dense, "-DSKR_X64_FIXED_CACHE_4WAY=0"]):
        test = subprocess.run([args.cc, *FLAGS, *invalid, "-fsyntax-only",
                               ROOT / "source/x64_run.c"], cwd=cwd, timeout=30,
                              capture_output=True)
        if not test.returncode or b"four-way comparison requires" not in test.stderr:
            raise RuntimeError("invalid configuration did not fail as expected")
    for ways, define in ((2, two), (4, four)):
        flags = [*FLAGS, dense, define, "-DSKR_DIAGNOSTIC_FIXED_CACHE=1"]
        fixture = ROOT / "tests/x64_dense_cache_ways.c"
        binary = cwd / "host"
        run([args.cc, *flags, fixture, "-o", binary], cwd)
        run([binary], cwd)
        compare(binary, sequences, ways, cwd)
        layout = ROOT / "tests/x64_fixed_cache_density_layout.c"
        run([args.cc, *flags, layout, EMIT, "-Wl,--gc-sections",
             *(ROOT / f"source/{s}.c" for s in ("usir", "x64_lift", "aarch64_emit")),
             "-o", binary], cwd)
        run([binary], cwd)
        if args.host_only:
            continue
        # Native workloads are explicit, even on an AArch64 development host.
        cc = [args.cross_cc, *flags, *ARM, "-DSKR_TEST_DENSE_EXECUTE=1"]
        run([*cc, "-c", *(ROOT / f"source/{s}.c" for s in CORE)], cwd)
        objects = [cwd / f"{s}.o" for s in CORE]
        cases = {
            "ways": [fixture, EMIT],
            "density": [EMIT],
            "diagnostics": [ARENA, EMIT, SPAN, "-Wl,--wrap=skr_native_code_execute_machine"],
            "regression": [ARENA],
            "prefix": [ARENA, SPAN],
            "concurrent": [ARENA],
            "bounds": [],
        }
        for case, extra in cases.items():
            tests = [] if case == "ways" else [ROOT / f"tests/x64_native_fixed_cache_{case}.c"]
            binary = cwd / ("arm-" + case)
            run([*cc, "-static", "-pthread", "-Wl,--gc-sections", *tests,
                 *extra, *objects, "-o", binary], cwd)
            run([args.qemu, "-cpu", "cortex-a57", binary], cwd)
            print(f"qemu-aarch64 ways={ways} {case} PASS", flush=True)
        if ways == 4:
            plain = [flag for flag in cc if flag != "-DSKR_DIAGNOSTIC_FIXED_CACHE=1"]
            binary = cwd / "arm-plain-ways"
            run([*plain, "-static", "-pthread", "-Wl,--gc-sections", fixture, EMIT,
                 *(ROOT / f"source/{s}.c" for s in CORE), "-o", binary], cwd)
            run([args.qemu, "-cpu", "cortex-a57", binary], cwd)
            print("qemu-aarch64 ways=4 diagnostics-off PASS", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    parser.add_argument("--cross-cc", default="aarch64-linux-gnu-gcc")
    parser.add_argument("--qemu", default="qemu-aarch64")
    parser.add_argument("--host-only", action="store_true")
    parser.add_argument("--g02-log", type=Path, help="optional pinned local G02 runner.log")
    parser.add_argument("--xorg", type=Path, help="optional pinned Xorg ELF for static PC input")
    options = parser.parse_args()
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    with tempfile.TemporaryDirectory() as tmp:
        gate(Path(tmp).resolve(), options)
