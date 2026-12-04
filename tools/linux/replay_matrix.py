#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare two trusted Linux images on a single Skrillex build lineage."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

from make_smoke_initramfs import MARKER, make_init, make_initramfs


def file_path(value):
    path = Path(value).resolve()
    if not path.is_file():
        raise argparse.ArgumentTypeError(f"expected a regular file: {value}")
    return path


def sha256(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def replay(cmd, mode, kernel, args, output):
    serial = output.with_suffix(".serial")
    diagnostic = output.with_suffix(".stop")
    with serial.open("xb") as out, diagnostic.open("xb") as err:
        try:
            result = subprocess.run(
                [*cmd, kernel, args.initrd, str(args.ram), str(args.budget),
                 mode, "--checkpoint"],
                stdout=out, stderr=err, timeout=args.timeout, check=False)
            code = result.returncode
            timed_out = False
        except subprocess.TimeoutExpired:
            code, timed_out = None, True
        except OSError as error:
            err.write(f"{error}\n".encode())
            code, timed_out = None, False
    # A stop is valid diagnostic evidence, not equal to a boot marker.
    with diagnostic.open("rb") as file:
        first = file.readline(4096).rstrip(b"\r\n")
        checkpoint = any(line.startswith(b"checkpoint-v2 ") for line in file)
    with serial.open("rb") as file:
        marker = any(line.rstrip(b"\r\n") == MARKER.rstrip(b"\n") for line in file)
    valid = code == 3 and first.startswith(b"stop=") and checkpoint
    return {"valid_diagnostic": valid, "timed_out": timed_out, "exit_code": code,
            "stop": first.decode("utf-8", errors="replace") if valid else None,
            "init_marker": valid and marker,
            "serial_sha256": sha256(serial), "diagnostic_sha256": sha256(diagnostic)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", required=True, type=file_path)
    parser.add_argument("--native-runner", type=file_path,
                        help="same source build, on AArch64 or via --qemu")
    parser.add_argument("--qemu", help="optional AArch64 user-mode launcher")
    for flag in ("arch", "ubuntu", "initrd"):
        parser.add_argument(f"--{flag}", required=True, type=file_path)
    parser.add_argument("--output", required=True, type=Path,
                        help="new directory for per-guest logs and report.json")
    parser.add_argument("--ram", type=int, default=256)
    parser.add_argument("--budget", type=int, default=8_000_000)
    parser.add_argument("--timeout", type=int, default=180, help="seconds per run")
    parser.add_argument("--require-init", action="store_true",
                        help="fail unless the generated smoke /init runs for every requested replay")
    args = parser.parse_args()
    if args.qemu and not args.native_runner:
        parser.error("--qemu requires --native-runner")
    if not (32 <= args.ram <= 1024 and 1 <= args.budget <= 2_000_000_000
            and 1 <= args.timeout <= 1800):
        parser.error("RAM, retirement budget or wall timeout is outside the supported range")
    kernels = {"arch": args.arch, "ubuntu": args.ubuntu}
    inputs = {name: sha256(path) for name, path in kernels.items()}
    if len(set(inputs.values())) != 2:
        parser.error("Arch and Ubuntu must be distinct kernel inputs")
    initrd_sha = sha256(args.initrd)
    smoke_sha = hashlib.sha256(make_initramfs(make_init())).hexdigest()
    if args.require_init and initrd_sha != smoke_sha:
        parser.error("--require-init needs the exact generated smoke initramfs; regenerate it with this interpreter")
    report = {"schema": 1, "kernel_sha256": inputs, "initrd_sha256": initrd_sha,
              "require_init": args.require_init, "generated_smoke_initrd": initrd_sha == smoke_sha,
              "runner_sha256": {"reference": sha256(args.runner)},
              "ram_mib": args.ram, "budget": args.budget, "timeout_s": args.timeout,
              "guests": {}}
    try:
        args.output.mkdir()
    except OSError as error:
        parser.error(str(error))
    commands = {"reference": [args.runner]}
    if args.native_runner:
        commands["native"] = ([args.qemu] if args.qemu else []) + [args.native_runner]
        report["runner_sha256"]["native"] = sha256(args.native_runner)
    ok = True
    for guest, kernel in kernels.items():
        record = {mode: replay(cmd, mode, kernel, args, args.output / f"{guest}-{mode}")
                  for mode, cmd in commands.items()}
        valid = all(run["valid_diagnostic"] for run in record.values())
        markers = all(run["init_marker"] for run in record.values())
        if "native" in record:
            fields = ("serial_sha256", "diagnostic_sha256")
            record["backend_parity"] = valid and all(
                record["reference"][key] == record["native"][key] for key in fields)
            ok = ok and record["backend_parity"]
        else:
            record["backend_parity"] = None
            ok = ok and valid
        record["smoke_init_reached"] = (report["generated_smoke_initrd"] and valid
                                        and markers)
        if args.require_init:
            ok = ok and record["smoke_init_reached"]
        report["guests"][guest] = record
    (args.output / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    # Only explicit gate mode requires kernel userspace evidence.
    if args.require_init:
        missing = [guest for guest, record in report["guests"].items()
                   if not record["smoke_init_reached"]]
        if missing:
            parser.exit(1, "Smoke /init not observed for every requested replay: "
                        + ", ".join(missing) + "\n")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
