#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build and compare unchanged and lookahead profiles on QEMU Cortex-A57."""
import resource
import subprocess
import tempfile
from pathlib import Path
from check_x64_dense_ways import ROOT, FLAGS, ARM, ARENA, CORE, SPAN, EMIT, run


def check(work):
    dense = "-DSKR_X64_FIXED_CACHE_DENSE=1"
    option = "-DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD="
    for flags in [[option + "1"], [dense, "-DSKR_X64_FIXED_CACHE_2WAY=1", option + "0"]]:
        test = subprocess.run(["cc", *FLAGS, *flags, "-fsyntax-only", ROOT / "source/x64_run.c"],
                              cwd=work, timeout=30, capture_output=True)
        if test.returncode == 0 or b"memory lookahead requires" not in test.stderr:
            raise RuntimeError("incorrect configuration gate")
    for ways in (2, 4):
        for enabled, diag in ((False, True), (True, True), (True, False)):
            cc = ["aarch64-linux-gnu-gcc", *FLAGS, *ARM, dense,
                  f"-DSKR_X64_FIXED_CACHE_{ways}WAY=1"]
            if enabled:
                cc += [option + "1"]
            if diag:
                cc += ["-DSKR_DIAGNOSTIC_FIXED_CACHE=1"]
            print(f"ways={ways} enabled={enabled} diagnostics={diag}", flush=True)
            run([*cc, "-c", *(ROOT / f"source/{s}.c" for s in CORE)], work)
            objects = [work / f"{s}.o" for s in CORE]
            for name in ("lookahead", "prefix", "diagnostics"):
                extra = [EMIT, "-Wl,--wrap=skr_native_code_execute_machine"] if name == "diagnostics" else []
                source = ROOT / f"tests/x64_native_fixed_cache_{name}.c"
                binary = work / name
                run([*cc, "-static", "-pthread", "-Wl,--gc-sections", source, ARENA,
                     SPAN, *extra, *objects, "-o", binary], work)
                run(["qemu-aarch64", "-cpu", "cortex-a57", binary], work)
    print("Memory lookahead matrix PASS")


if __name__ == "__main__":
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(tmp))
