#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Focused native09 dense observer off/on controls. No device or boot test.

Reuses PR1708's real MMU/reference fixture. AArch64 mode executes generated
code on Cortex-A57 QEMU; host mode proves emitted bytes and default objects.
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
CPU = ["-DSKR_DIAGNOSTIC_" + name for name in
       ("TRACK_OS_XMM", "X87_SOFTFLOAT", "SSE_SOFTFLOAT", "SSE_UNMASKED", "PROBE_AMD64_V1")]
DENSE = ["-DSKR_X64_FIXED_CACHE_2WAY=1", "-DSKR_X64_FIXED_CACHE_DENSE=1"]
FIELDS = "lookups hit_prefix hit_full misses miss_empty miss_pc miss_span miss_budget miss_system miss_bytes prefix_skip_key prefix_skip_tail prefix_probes prefix_matches prefix_short prefix_changed full_fetches full_fetch_short fetch_ad_commits fetch_ad_retries lift_attempts lift_failures emit_attempts emit_success emit_failures emitter_calls overflow_retries overflow_executions".split()
BASE_RUNNER_SHA = "a5f7fae2c0d2f426196173e3cac032cb987cd46d6b45d2d74989a85c48ccbac2"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def need(condition, detail):
    if not condition:
        raise RuntimeError(detail)


def output_fields(stderr, prefix):
    return [dict(word.split(b"=", 1) for word in line.split()[1:])
            for line in stderr.splitlines() if line.startswith(prefix)]


def source_seals(root):
    paths = [*root.glob("include/skrillex/*.h"), *root.glob("source/*.c"),
             *root.glob("source/**/*.h"), *root.glob("source/*.cc"), *root.glob("tools/linux/*.[ch]"),
             root / "Makefile", *root.glob("tools/build/*.mk"),
             *root.glob("third_party/bochs-softfloat3e/**/*"),
             *root.glob("tests/x64*fixed_cache*"), root / "tests/x64_paged_regression.c",
             root / "tests/x64_dense_cache_stats.c", root / "tests/check_x64_dense_cache_diagnostics.py",
             root / "tests/linux_replay_cli.py"]
    return {str(p.relative_to(root)): sha(p.read_bytes()) for p in sorted(set(paths)) if p.is_file()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--baseline", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--mode", choices=("host", "aarch64"), required=True)
    parser.add_argument("--cc")
    parser.add_argument("--qemu", default="qemu-aarch64")
    args = parser.parse_args()
    source, baseline, out = args.source.resolve(), args.baseline.resolve(), args.output.resolve()
    arm = args.mode == "aarch64"
    cc = args.cc or ("aarch64-linux-gnu-gcc" if arm else "gcc")
    need(sha((baseline / "source/x64_run.c").read_bytes()) == BASE_RUNNER_SHA,
         "baseline runner is not the audited native09 source")
    out.mkdir(parents=True, exist_ok=False)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    for key in ("LD_PRELOAD", "LD_AUDIT", "QEMU_LOG", "QEMU_STRACE"):
        os.environ.pop(key, None)
    pins = source_seals(source)
    report = {"schema": "dense-cache-diagnostics-controls-v2", "mode": args.mode,
        "source_sha256": pins, "baseline_runner_sha256": BASE_RUNNER_SHA,
        "published_baseline_commit": "df4adc4b074d9fbe96ec29cff298e11bec175c58",
        "baseline_tree": "c96942e46fef49eeeed87a64275fe843457df393",
        "cpu_flags": CPU, "cache_flags": DENSE, "records": [], "complete": False,
        "physical_execution": False, "aarch64_generated_execution": False,
        "linux_boot": False, "performance_claim": False}

    def save():
        temp = out / "result.json.tmp"
        temp.write_text(json.dumps(report, indent=2) + "\n")
        temp.replace(out / "result.json")

    def run(name, argv, cwd=source, expected=0, timeout=180):
        start = time.monotonic()
        result = subprocess.run(list(map(str, argv)), cwd=cwd, stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=timeout)
        (out / (name + ".stdout")).write_bytes(result.stdout)
        (out / (name + ".stderr")).write_bytes(result.stderr)
        report["records"].append({"name": name, "argv": list(map(str, argv)), "cwd": str(cwd),
            "exit_code": result.returncode, "expected": expected,
            "elapsed_seconds": time.monotonic() - start,
            "stdout_sha256": sha(result.stdout), "stderr_sha256": sha(result.stderr)})
        save()
        need(result.returncode == expected, f"{name}: exit {result.returncode}, expected {expected}: {result.stderr[-2000:]!r}")
        print(name + ": PASS", flush=True)
        return result

    target = ["-mcpu=cortex-a57", "-mno-outline-atomics", "-mgeneral-regs-only", "-mstrict-align"] if arm else []
    base_flags = ["-Iinclude", "-Isource", "-Itools/linux", "-O2", "-UNDEBUG", "-std=c11",
        "-Wall", "-Wextra", "-Werror", "-Wpedantic", "-D_GNU_SOURCE", *CPU, *target]
    fixed_flags = [*base_flags, "-include", "tests/x64_native_fixed_cache_config.h", *DENSE,
        "-DSKR_X64_SYSTEM_CANONICAL_PAIR",
        "-ffreestanding", "-fno-builtin", "-ffunction-sections", "-fdata-sections"]
    launch = [args.qemu, "-cpu", "cortex-a57"] if arm else []
    report["compile_flags"] = fixed_flags
    try:
        run("compiler", [cc, "--version"])
        if arm:
            run("qemu", [args.qemu, "--version"])
        report["default_object_byte_identical"] = {}
        for label, path, flags in (("ordinary-runner", "source/x64_run.c", base_flags),
            ("dense-runner", "source/x64_run.c", fixed_flags),
            ("replay-system", "tools/linux/replay_system.c", fixed_flags),
            ("replay-output", "tools/linux/replay.c", fixed_flags)):
            objects = []
            for tag, root in (("baseline", baseline), ("candidate", source)):
                output = out / (label + "-" + tag + ".o")
                run(label + "-" + tag, [cc, *flags, "-c", path, "-o", output], cwd=root)
                objects.append(output.read_bytes())
            need(objects[0] == objects[1], "macro-absent object changed: " + label)
            report["default_object_byte_identical"][label] = {"bytes": len(objects[0]), "sha256": sha(objects[0])}
        run("numeric-build", [cc, *base_flags, "-DSKR_DIAGNOSTIC_FIXED_CACHE", "-static",
            "tests/x64_dense_cache_stats.c", "-o", out / "numeric"])
        run("numeric", [*launch, out / "numeric"], timeout=20)
        build = out / "numeric-libraries"
        libroot = build / "aarch64" if arm else build
        libraries = [libroot / name for name in ("libskrillex-x87-softfloat.a", "libskrillex-softfloat.a")]
        run("libraries-build", ["make", "-j2", "BUILD_DIR=" + str(build),
            ("CROSS_CC=" if arm else "CC=") + cc, *libraries], timeout=240)
        libpins = {str(p): sha(p.read_bytes()) for p in libraries}
        report["numeric_libraries"] = libpins
        actual = []
        for enabled in (0, 1):
            name = "dense-" + ("on" if enabled else "off")
            defines = ["-DSKR_DIAGNOSTIC_FIXED_CACHE"] if enabled else []
            run(name + "-build", [cc, *fixed_flags, *defines, "-static", "-pthread",
                "-Wl,--gc-sections", "-Wl,--wrap=skr_machine_ram_span",
                "-Wl,--wrap=skr_aarch64_emit_machine", "-Wl,--wrap=skr_native_code_execute_machine",
                "tests/x64_native_fixed_cache_diagnostics.c", "tests/x64_native_fixed_cache_arena.c",
                *CORE, *libraries, "-o", out / name])
            actual.append(run(name, [*launch, out / name], timeout=40))
        need(actual[0].stdout == actual[1].stdout and actual[0].stderr == actual[1].stderr,
             "dense off/on guest, fault, fetch, emission or sync observations changed")
        for marker in (b"dense-boundary bytes=4096 emitter_calls=1 byte-parity=PASS",
                       b"dense-boundary bytes=4112 emitter_calls=2 byte-parity=PASS",
                       b"unchanged-arena=PASS"):
            need(marker in actual[1].stdout, "missing boundary control: " + repr(marker))
        report["off_on_output_identical"] = True
        if arm:
            need(b"Dense observer: exact-fit, uncached overflow, refusal and regeneration parity PASS" in actual[1].stdout,
                 "generated-code boundary controls did not run")
            need(b"Fixed-cache observations: native/reference state, faults and memory parity PASS" in actual[1].stdout,
                 "existing MMU observer controls did not run")
            report["aarch64_generated_execution"] = True
            cli_build = out / "cli-build"
            cli = cli_build / "aarch64/ld16-fixed-replay"
            run("cli-build", ["make", "-j1", "BUILD_DIR=" + str(cli_build), "CROSS_CC=" + cc,
                "CPPFLAGS=" + " ".join(["-Iinclude", "-UNDEBUG", *CPU, *DENSE, "-DSKR_DIAGNOSTIC_FIXED_CACHE"]),
                "LDFLAGS=" + " ".join(map(str, libraries)),
                "CFLAGS=" + " ".join(["-O2", *target, "-ffreestanding", "-fno-builtin",
                    "-ffunction-sections", "-fdata-sections"]), cli], timeout=240)
            kernel, initrd = out / "synthetic", out / "initrd"
            data = image(long_rep=True)
            struct.pack_into("<I", data, 0x268, 0x100)
            struct.pack_into("<4sIII", data, 2816, b"LToP", 16, 16, 0x80000009)
            kernel.write_bytes(data); initrd.write_bytes(b"I")
            command = [*launch, cli, kernel, initrd, "32", "20000", "native", "--progress=1"]
            plain = run("cli-plain", command, expected=3, timeout=30)
            stats = run("cli-stats", [*command, "--runtime-stats", "--clock-host-monotonic"], expected=3, timeout=30)
            need(plain.stdout == stats.stdout == b"Z" * 3073 + b"cI", "synthetic CLI guest output changed")
            need(not output_fields(plain.stderr, b"fixed-cache-stats "), "diagnostics printed without --runtime-stats")
            raw = output_fields(stats.stderr, b"runtime-stats ")
            diag = output_fields(stats.stderr, b"fixed-cache-stats ")
            need(raw and len(raw) == len(diag), "snapshot pairing")
            previous = {name: 0 for name in FIELDS}
            for ordinary, observed in zip(raw, diag):
                need(set(observed) == {x.encode() for x in FIELDS + ["version", "final", "retired", "calls", "overflow"]}, "counter schema")
                need(observed[b"version"] == b"2" and observed[b"overflow"] == b"0", "counter version/overflow")
                need(all(observed[key] == ordinary[key] for key in (b"final", b"retired", b"calls")), "snapshot identity")
                values = {name: int(observed[name.encode()]) for name in FIELDS}
                need(all(values[name] >= previous[name] for name in FIELDS), "nonmonotonic aggregate")
                need(values["emitter_calls"] == values["emit_attempts"] + values["overflow_retries"], "actual emission partition")
                need(values["emit_attempts"] == values["emit_success"] + values["emit_failures"], "logical emission partition")
                previous = values
            need(diag[-1][b"final"] == b"1" and previous["emit_success"] and previous["hit_prefix"], "final aggregate empty")
            report["cli_aggregate_and_default_silence"] = True
        else:
            need(b"generated execution not claimed" in actual[1].stdout, "host scope marker missing")
        need(libpins == {str(p): sha(p.read_bytes()) for p in libraries}, "numeric libraries changed")
        need(pins == source_seals(source), "source changed during qualification")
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
