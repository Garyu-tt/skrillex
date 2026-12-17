#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Hosted ABI2 prefix test. Requires the external producer and #1523 pair."""
from hashlib import sha256
from pathlib import Path
import subprocess
import sys
import tempfile


def run(cmd, status=0):
    p = subprocess.run(cmd, capture_output=True, timeout=100)
    if p.returncode != status:
        raise SystemExit(f"{cmd[0]}: rc={p.returncode} {p.stderr[-640:]!r}")
    return p


def check_file(path, size, digest):
    if path.stat().st_size != size or sha256(path.read_bytes()).hexdigest() != digest:
        raise SystemExit(f"Unexpected input: {path}")


def manifest_bytes():
    # Supply the receiver with independent expectations, never hashes
    # computed from the staged buffer or values from the mailbox.
    path = Path(__file__).resolve().parents[1] / "docs/linux-replay-inputs.sha256"
    records = {}
    for line in path.read_text(encoding="ascii").splitlines():
        digest, name = line.split()
        if name in records or len(digest) != 64:
            raise SystemExit(f"Invalid input manifest entry: {name}")
        records[name] = bytes.fromhex(digest)
    return records["bzImage"] + records["initramfs.gz"]


if len(sys.argv) != 5:
    raise SystemExit("usage: linux_direct16_input_session.py BUILD_DIR PRODUCER KERNEL INITRD")
build, producer, kernel, initrd = [Path(x).resolve() for x in sys.argv[1:]]
check_file(kernel, 15128968, "fc6f2a37b8dafff46ac1ff66361503b1f6eeab0e2df680447299235b7d6453be")
check_file(initrd, 209, "b16de6eb52651e62bd363383c1e5f6d7bc33f9386ee83050fe31d886b6eec85d")
with tempfile.TemporaryDirectory() as folder:
    page = Path(folder) / "mailbox"
    manifest = Path(folder) / "expected-digests"
    manifest.write_bytes(manifest_bytes())
    page.write_bytes(run([producer, "--emit"]).stdout)
    check_file(page, 4096, "518390438cfae949934cca3958314d2ffb46b3ccc760dcc733437ed493993e24")
    ref = run([build / "ld16-reference", kernel, initrd, "1536", "32768", "reference",
               "--profile16", "--progress=8192"], 3)
    arm = run(["qemu-aarch64", "-cpu", "cortex-a57", build / "aarch64/ld16-input-session",
               page, kernel, initrd, manifest])
    if arm.stderr.splitlines().count(b"staged integrity: rejected before bank clear and guest entry") != 1:
        raise SystemExit("Missing A57 staged integrity rejection")
    if ref.stdout or arm.stdout:
        raise SystemExit("Unexpected output during prefix probe")
    lines = ref.stderr.splitlines()
    stop = b"stop=guest instruction budget exhausted "
    if not lines or not lines[-1].startswith(stop) or b" retired=32768 " not in lines[-1]:
        raise SystemExit(f"Unexpected reference stop: {ref.stderr!r}")
    expected = [line for line in lines if line.startswith(b"progress ")]
    expected.append(b"prefix " + lines[-1][len(stop):])
    actual = [line for line in arm.stderr.splitlines() if line.startswith((b"progress ", b"prefix "))]
    print(arm.stderr.decode(), end="")
    if len(expected) != 4 or actual != expected:
        raise SystemExit(f"Prefix mismatch: expected {expected}, got {actual}")
    print("Hosted ABI2 / Fixed128 prefix matches reference. No EL3, physical memory or boot claim.")
