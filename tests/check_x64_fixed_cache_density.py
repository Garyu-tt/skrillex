#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Qualify the opt-in dense fixed cache with retained, bounded evidence.

Host mode proves emitted bytes, layout, session controls and the unchanged
default object. AArch64 mode additionally executes real generated code under
QEMU and reuses the existing prefix/fault, SMC, concurrent and bounds controls.
Neither mode is a physical Switch test or a Linux boot/performance result.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import resource
import subprocess
import sys
import time

if not __debug__:
    raise SystemExit("Fixed-cache density qualification requires enabled Python assertions")

CORE = "source/usir.c source/aarch64_emit.c source/block_cache.c source/x64_lift.c source/x64_run.c source/x64_interrupt.c source/x64_lapic.c source/x64_mmu.c source/machine.c source/x64_syscall.c source/x64_cpuid.c source/native_code.c".split()
CPU = ["-DSKR_DIAGNOSTIC_" + name for name in
       ("TRACK_OS_XMM", "X87_SOFTFLOAT", "SSE_SOFTFLOAT", "SSE_UNMASKED", "PROBE_AMD64_V1")]
PINS = ["Makefile", "tools/build/cache_density.mk", "source/x64_native_fixed_cache.h",
        "source/x64_native_fixed_cache_dense.h", "tests/x64_native_fixed_cache_config.h",
        "tests/x64_fixed_cache_density_layout.c", "tests/x64_native_fixed_cache_density.c",
        "tests/x64_native_fixed_cache_collisions.c", "tests/x64_native_fixed_cache_prefix.c",
        "tests/x64_native_fixed_cache_arena.c", "tests/x64_native_fixed_cache_concurrent.c",
        "tests/x64_native_fixed_cache_bounds.c", "tests/x64_native_fixed_cache_regression.c",
        "tests/x64_paged_regression.c", "tests/check_x64_fixed_cache_density.py", *CORE]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source", type=Path, default=Path(__file__).resolve().parents[1])
    p.add_argument("--baseline", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--mode", choices=("host", "aarch64"), required=True)
    p.add_argument("--cc")
    p.add_argument("--qemu", default="qemu-aarch64")
    args = p.parse_args()
    source, baseline, out = args.source.resolve(), args.baseline.resolve(), args.output.resolve()
    cc = args.cc or ("aarch64-linux-gnu-gcc" if args.mode == "aarch64" else "cc")
    arm = args.mode == "aarch64"
    out.mkdir(parents=True, exist_ok=False)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    for name in ("LD_PRELOAD", "LD_AUDIT", "QEMU_LOG", "QEMU_STRACE"):
        os.environ.pop(name, None)
    pins = {name: sha((source / name).read_bytes()) for name in PINS}
    report = {"schema": "fixed-cache-density-controls-v1", "mode": args.mode,
              "source_sha256": pins, "baseline_runner_sha256": sha((baseline / "source/x64_run.c").read_bytes()),
              "records": [], "complete": False, "physical_execution": False,
              "aarch64_generated_execution": False, "linux_boot": False,
              "performance_claim": False, "arena_bytes": 8 * 1024 * 1024,
              "dense_slots": 1536, "slot_bytes": 4096, "overflow_bytes": 65536}

    def save():
        tmp = out / "result.json.tmp"
        tmp.write_text(json.dumps(report, indent=2) + "\n")
        tmp.replace(out / "result.json")

    def run(name, argv, cwd=source, timeout=180):
        started = time.monotonic()
        proc = subprocess.run([str(a) for a in argv], cwd=cwd, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, timeout=timeout)
        (out / (name + ".stdout")).write_bytes(proc.stdout)
        (out / (name + ".stderr")).write_bytes(proc.stderr)
        report["records"].append({"name": name, "argv": list(map(str, argv)),
            "cwd": str(cwd), "exit_code": proc.returncode,
            "elapsed_seconds": time.monotonic() - started,
            "stdout_sha256": sha(proc.stdout), "stderr_sha256": sha(proc.stderr)})
        save()
        assert proc.returncode == 0, (name, proc.returncode, proc.stderr[-3000:])
        print(name + ": PASS", flush=True)
        return proc

    flags = ["-Iinclude", "-Isource", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wpedantic",
             "-D_GNU_SOURCE", "-include", "tests/x64_native_fixed_cache_config.h",
             "-DSKR_X64_FIXED_CACHE_2WAY=1", "-UNDEBUG", *CPU,
             "-DSKR_X64_SYSTEM_CANONICAL_PAIR", "-ffunction-sections", "-fdata-sections"]
    target = ["-mcpu=cortex-a57", "-mno-outline-atomics", "-mgeneral-regs-only", "-mstrict-align",
              "-ffreestanding", "-fno-builtin"] if arm else []
    report["compile_flags"] = [*flags, *target]
    try:
        run("compiler", [cc, "--version"])
        if arm:
            run("qemu", [args.qemu, "--version"])
        objects = []
        for name, root in (("baseline", baseline), ("default", source)):
            obj = out / (name + "-x64_run.o")
            run("object-" + name, [cc, *flags, *target, "-c", "source/x64_run.c", "-o", obj], cwd=root)
            objects.append(obj.read_bytes())
        assert objects[0] == objects[1], "macro-absent default runner object changed"
        report["default_object_byte_identical"] = {"bytes": len(objects[0]), "sha256": sha(objects[0])}

        build = out / "build"
        sub = build / "aarch64" if arm else build
        binaries = [sub / ("cache-density-" + name) for name in
                    ("layout-wide", "layout-dense", "wide", "dense")]
        cflags = "-O2 " + " ".join(target)
        run("density-build", ["make", "-j2", "BUILD_DIR=" + str(build),
            ("CROSS_CC=" if arm else "CC=") + cc, "CFLAGS=" + cflags, *binaries], timeout=300)
        launcher = [args.qemu, "-cpu", "cortex-a57"] if arm else []
        for binary in binaries:
            result = run(binary.name, [*launcher, binary], timeout=60)
            report.setdefault("binary_sha256", {})[binary.name] = sha(binary.read_bytes())
            if binary.name in ("cache-density-wide", "cache-density-dense"):
                if arm:
                    assert b"capacity, overflow, sessions, reference equivalence: PASS" in result.stdout
                    assert b"native_all_slots" in result.stdout and b"native_overflow" in result.stdout
                else:
                    assert b"native gate not claimed" in result.stdout

        if arm:
            libraries = [sub / "libskrillex-x87-softfloat.a", sub / "libskrillex-softfloat.a"]
            report["numerical_libraries"] = {str(q): sha(q.read_bytes()) for q in libraries}
            for geometry in ("wide", "dense"):
                define = ["-DSKR_X64_FIXED_CACHE_DENSE=1"] if geometry == "dense" else []
                for case in ("regression", "prefix", "concurrent", "bounds"):
                    name = geometry + "-" + case
                    binary = out / name
                    extra = [] if case == "bounds" else ["tests/x64_native_fixed_cache_arena.c"]
                    if case == "prefix":
                        extra.append("-Wl,--wrap=skr_machine_ram_span")
                    run(name + "-build", [cc, *flags, *target, *define, "-static", "-pthread",
                        "-Wl,--gc-sections", "tests/x64_native_fixed_cache_" + case + ".c",
                        *extra, *CORE, *libraries, "-o", binary], timeout=180)
                    run(name, [*launcher, binary], timeout=60)
                    report["binary_sha256"][name] = sha(binary.read_bytes())
            report["aarch64_generated_execution"] = True
            report["reused_controls"] = ["SMC", "prefix and paging faults", "concurrent leases", "invalid arena bounds"]
        assert pins == {name: sha((source / name).read_bytes()) for name in PINS}, "source changed during qualification"
        report["complete"] = report["pass"] = True
    except Exception as error:
        report["pass"] = False
        report["error"] = repr(error)
        raise
    finally:
        save()
    print(json.dumps({"pass": True, "mode": args.mode, "commands": len(report["records"]), "output": str(out)}))


if __name__ == "__main__":
    main()
