#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent original-byte fixture, real transport and opt-in CLI checks."""
import argparse
import hashlib
import importlib.util
import pathlib
import random
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--replay")
    parser.add_argument("command", nargs="+")
    args = parser.parse_args()
    packer = load("pack_disk", ROOT / "tools/linux/pack_compressed_disk.py")
    cli = load("replay_fixture", ROOT / "tests/linux_replay_cli.py")
    rng = random.Random(20261218)
    with tempfile.TemporaryDirectory() as temp:
        directory = pathlib.Path(temp)
        raw, base, cow = (directory / name for name in ("original.raw", "base.skrz", "root.cow"))
        data = bytes(65536) + rng.randbytes(65536) + b"A" * 65536 + rng.randbytes(512)
        raw.write_bytes(data)
        receipt = packer.pack(raw, base, expected=hashlib.sha256(data).hexdigest())
        base_digest = hashlib.sha256(base.read_bytes()).digest()
        ran = subprocess.run(args.command + [str(base), str(raw), str(cow)], capture_output=True, timeout=60)
        assert ran.returncode == 0, (ran.stdout, ran.stderr)
        print(ran.stdout.decode(), end="")
        if args.replay:
            kernel, initrd = directory / "kernel", directory / "initrd"
            kernel.write_bytes(cli.image())
            initrd.write_bytes(b"I")
            cmd = [args.replay, str(kernel), str(initrd), "32", "100", "reference"]
            ro = subprocess.run(cmd + [f"--disk-zstd={base}"], capture_output=True, timeout=30)
            assert ro.returncode == 3 and ro.stdout == b"cI", ro
            assert b"virtio-blk mode=ro" in ro.stderr and b"backend=zstd" in ro.stderr, ro.stderr
            assert receipt["original_sha256"].encode() in ro.stderr
            rw = subprocess.run(cmd + [f"--disk-zstd={base}", f"--disk-cow={cow}",
                                       "--disk-cow-limit-mib=1"], capture_output=True, timeout=30)
            assert rw.returncode == 3 and rw.stdout == b"cI", rw
            assert b"virtio-blk mode=rw" in rw.stderr and b"overlay-cap=1048576" in rw.stderr, rw.stderr
            before = cow.read_bytes()
            for options in (
                [f"--disk-zstd={base}", f"--disk-rw={raw}"],
                [f"--disk-zstd={base}", f"--disk-zstd={base}"],
                [f"--disk-zstd={base}", f"--disk-cow={cow}"],
                [f"--disk-zstd={base}", "--disk-cow-limit-mib=1"],
                [f"--disk-cow={cow}", "--disk-cow-limit-mib=1"],
                [f"--disk-zstd={base}", f"--disk-cow={cow}", "--disk-cow-limit-mib=0"],
                [f"--disk-zstd={base}", f"--disk-cow={cow}", "--disk-cow-limit-mib=1025"],
                [f"--disk-zstd={base}", f"--disk-cow={cow}", "--disk-cow-limit-mib=18446744073709551616"],
                [f"--disk-zstd={base}", f"--disk-cow={cow}", "--disk-cow-limit-mib=1", "--disk-cow-limit-mib=1"],
            ):
                refused = subprocess.run(cmd + options, capture_output=True, timeout=30)
                assert refused.returncode == 2 and not refused.stdout, refused
                assert cow.read_bytes() == before
            print("Compressed disk CLI: explicit RO/COW/cap, unchanged inputs and atomic option refusal: PASS")
        assert raw.read_bytes() == data
        assert hashlib.sha256(base.read_bytes()).digest() == base_digest


if __name__ == "__main__":
    main()
