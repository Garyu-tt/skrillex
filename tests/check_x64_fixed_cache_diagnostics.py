#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Bounded opt-in counter controls; real AArch64/QEMU, never a device test.

Keep the output directory as evidence. This does not run the broad fixed-cache
suite. --baseline adds byte comparisons of three default compiler objects.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import resource
import struct
import subprocess
import sys
import time

sys.dont_write_bytecode = True
from linux_replay_cli import image

CORE = "source/usir.c source/block_cache.c source/x64_lift.c source/x64_run.c source/machine.c source/x64_mmu.c source/x64_lapic.c source/x64_interrupt.c source/x64_syscall.c source/x64_cpuid.c source/aarch64_emit.c source/native_code.c".split()
PINS = ["include/skrillex/x64_fixed_cache_stats.h", "include/skrillex/x64_run.h",
        "source/x64_run.c", "source/x64_native_fixed_cache.h",
        "tools/linux/replay.c", "tools/linux/replay_stats.h",
        "tests/x64_native_fixed_cache_diagnostics.c", "tests/x64_native_fixed_cache_prefix.c",
        "tests/x64_fixed_cache_stats.c", "tests/check_x64_fixed_cache_diagnostics.py"]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def fields(stderr, prefix):
    return [dict(word.split(b"=", 1) for word in line.split()[1:])
            for line in stderr.splitlines() if line.startswith(prefix)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--cc", default=os.environ.get("CROSS_CC", "aarch64-linux-gnu-gcc"))
    parser.add_argument("--qemu", default=os.environ.get("QEMU_AARCH64", "qemu-aarch64"))
    args = parser.parse_args()
    source, out = args.source.resolve(), args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    for key in ("LD_PRELOAD", "LD_AUDIT", "QEMU_LOG", "QEMU_STRACE"):
        os.environ.pop(key, None)
    records = []
    pins = {name: sha((source / name).read_bytes()) for name in PINS}
    report = {"schema": "fixed-cache-diagnostics-controls-v1", "source_sha256": pins,
              "records": records, "complete": False, "physical_execution": False}

    def save():
        tmp = out / "result.json.tmp"
        tmp.write_text(json.dumps(report, indent=2) + "\n")
        tmp.replace(out / "result.json")

    def run(name, argv, *, cwd=source, expected=0, timeout=90):
        start = time.monotonic()
        result = subprocess.run([str(x) for x in argv], cwd=cwd,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=timeout)
        (out / (name + ".stdout")).write_bytes(result.stdout)
        (out / (name + ".stderr")).write_bytes(result.stderr)
        records.append(dict(name=name, argv=[str(x) for x in argv], cwd=str(cwd),
                            exit_code=result.returncode, elapsed_seconds=time.monotonic() - start,
                            stdout_sha256=sha(result.stdout), stderr_sha256=sha(result.stderr)))
        save()
        assert result.returncode == expected, (name, result.returncode, result.stderr[-3000:])
        return result

    flags = ["-Iinclude", "-Isource", "-Itools/linux", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wpedantic",
             "-mcpu=cortex-a57", "-mno-outline-atomics", "-mgeneral-regs-only", "-mstrict-align",
             "-D_GNU_SOURCE", "-include", "tests/x64_native_fixed_cache_config.h",
             "-ffreestanding", "-fno-builtin", "-ffunction-sections", "-fdata-sections"]
    try:
        run("compiler", [args.cc, "--version"])
        run("qemu", [args.qemu, "--version"])
        run("numeric-build", [args.cc, "-Iinclude", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wpedantic",
                              "-DSKR_DIAGNOSTIC_FIXED_CACHE", "-static", "tests/x64_fixed_cache_stats.c", "-o", out / "numeric"])
        run("numeric", [args.qemu, "-cpu", "cortex-a57", out / "numeric"], timeout=20)
        for assoc in (0, 1):
            actual = []
            for enabled in (0, 1):
                name = f"control-{assoc}-{enabled}"
                defines = (["-DSKR_X64_FIXED_CACHE_2WAY=1"] if assoc else []) + (["-DSKR_DIAGNOSTIC_FIXED_CACHE"] if enabled else [])
                run(name + "-build", [args.cc, *flags, *defines,
                    "-static", "-pthread", "-Wl,--gc-sections", "-Wl,--wrap=skr_machine_ram_span",
                    "-Wl,--wrap=skr_aarch64_emit_machine", "-Wl,--wrap=skr_native_code_execute_machine",
                    "tests/x64_native_fixed_cache_diagnostics.c", "tests/x64_native_fixed_cache_arena.c",
                    *CORE, "-o", out / name])
                actual.append(run(name, [args.qemu, "-cpu", "cortex-a57", out / name], timeout=20))
            assert actual[0].stdout == actual[1].stdout, f"off/on guest/fault/fetch outcomes changed in geometry {assoc}"
            assert actual[0].stderr == actual[1].stderr, f"off/on native sync count changed in geometry {assoc}"
        report["direct_and_two_way_off_on_stdout_stderr_identical"] = True

        if args.baseline:
            baseline = args.baseline.resolve()
            compared = []
            for path in ("source/x64_run.c", "tools/linux/replay.c", "tools/linux/replay_system.c"):
                objects = []
                for label, checkout in (("baseline", baseline), ("candidate", source)):
                    obj = out / (Path(path).stem + "-" + label + ".o")
                    run("default-object-" + Path(path).stem + "-" + label,
                        [args.cc, *flags, "-c", path, "-o", obj], cwd=checkout)
                    objects.append(obj.read_bytes())
                assert objects[0] == objects[1], f"default object changed: {path}"
                compared.append({"path": path, "bytes": len(objects[0]), "sha256": sha(objects[0])})
            report["default_objects_byte_identical"] = compared

        # A small real CLI guest proves aggregate/output plumbing and that the
        # extra line remains silent unless the existing --runtime-stats is set.
        build = out / "cli-build"
        binary = build / "aarch64/ld16-fixed-replay"
        run("cli-build", ["make", "-j1", "BUILD_DIR=" + str(build), "CROSS_CC=" + args.cc,
            "CPPFLAGS=-Iinclude -DSKR_DIAGNOSTIC_FIXED_CACHE", "CFLAGS=-O2", binary], timeout=120)
        kernel, initrd = out / "synthetic", out / "initrd"
        data = image(long_rep=True)
        struct.pack_into("<I", data, 0x268, 0x100)
        struct.pack_into("<4sIII", data, 2816, b"LToP", 16, 16, 0x80000009)
        kernel.write_bytes(data); initrd.write_bytes(b"I")
        command = [args.qemu, "-cpu", "cortex-a57", binary, kernel, initrd, "32", "20000", "native"]
        plain = run("cli-plain", [*command, "--progress=1"], expected=3, timeout=20)
        stats = run("cli-stats", [*command, "--progress=1", "--runtime-stats"], expected=3, timeout=20)
        seeded = run("cli-seeded", [*command, "--runtime-stats", "--rng-seed-host"], expected=3, timeout=20)
        assert plain.stdout == stats.stdout == seeded.stdout == b"Z" * 3073 + b"cI"
        assert not fields(plain.stderr, b"fixed-cache-stats ")
        ordinary = lambda b: b"\n".join(l for l in b.splitlines() if not l.startswith((b"runtime-stats ", b"fixed-cache-stats ")))
        assert ordinary(plain.stderr) == ordinary(stats.stderr)
        raw, diag = fields(stats.stderr, b"runtime-stats "), fields(stats.stderr, b"fixed-cache-stats ")
        assert len(raw) == len(diag) == 4
        names = "lookups hit_prefix hit_full misses miss_empty miss_pc miss_span miss_budget miss_system miss_bytes prefix_skip_key prefix_skip_tail prefix_probes prefix_matches prefix_short prefix_changed full_fetches full_fetch_short fetch_ad_commits fetch_ad_retries lift_attempts lift_failures emit_attempts emit_success emit_failures".split()
        previous = {name: 0 for name in names}
        for r, d in zip(raw, diag):
            assert all(d[k] == r[k] for k in (b"final", b"retired", b"calls"))
            assert set(d) == {s.encode() for s in names + ["version", "final", "retired", "calls", "overflow"]}
            assert d[b"version"] == b"1" and d[b"overflow"] == b"0"
            v = {name: int(d[name.encode()]) for name in names}
            assert all(v[name] >= previous[name] for name in names)
            assert v["lookups"] == v["hit_prefix"] + v["hit_full"] + v["misses"]
            assert v["misses"] == sum(v[name] for name in names if name.startswith("miss_"))
            assert v["prefix_probes"] == v["prefix_matches"] + v["prefix_short"] + v["prefix_changed"]
            assert v["emit_attempts"] == v["emit_success"] + v["emit_failures"]
            previous = v
        assert diag[-1][b"retired"] == b"15380" and diag[-1][b"calls"] == b"5" and diag[-1][b"final"] == b"1"
        assert previous["hit_prefix"] and previous["emit_success"]
        assert len(fields(seeded.stderr, b"fixed-cache-stats ")) == 1
        assert b"sensitive-diagnostics=omitted" in seeded.stderr
        assert not any(s in seeded.stderr for s in (b"guest-xmm", b"guest-read", b"guest-bytes", b" rax=", b" rcx="))
        report["cli_aggregate_default_and_seed_redaction"] = True
        assert pins == {name: sha((source / name).read_bytes()) for name in PINS}
        report["complete"] = report["pass"] = True
    except Exception as error:
        report["pass"] = False
        report["error"] = repr(error)
        raise
    finally:
        save()
    print(json.dumps({"pass": True, "commands": len(records), "output": str(out)}))


if __name__ == "__main__":
    main()
