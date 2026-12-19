#!/usr/bin/env python3
"""Check the byte-preserved SSE extension and its original shared source pin."""
import hashlib
from pathlib import Path, PurePosixPath
import subprocess
import sys

from verify_softfloat_vendor import load_manifest


def require(condition, detail):
    if not condition:
        raise ValueError(f"SSE SoftFloat source verification failed: {detail}")


def main():
    repository = Path(__file__).resolve().parents[1]
    root = repository / "third_party/bochs-softfloat3e"
    manifest = load_manifest(root / "sse-manifest.json")
    pin = "0fa85971024ed751d9660a3c9fdc56df07e6984b"
    require(manifest["upstream"] == "https://github.com/bochs-emu/Bochs", "repository")
    require(manifest["commit"] == pin and manifest["errors"] == [], "pin/errors")
    expected = set()
    for record in manifest["files"]:
        name = record["path"]
        path = PurePosixPath(name)
        require(not path.is_absolute() and ".." not in path.parts and str(path) == name and name.endswith(".cc"), name)
        require(name not in expected, f"duplicate {name}")
        expected.add(name)
        target = root / "sse-upstream" / name
        require(target.is_file() and not target.is_symlink(), name)
        content = target.read_bytes()
        require(len(content) == record["size"], name)
        require(hashlib.sha256(content).hexdigest() == record["sha256"], name)
        require(hashlib.sha1(b"blob " + str(len(content)).encode() + b"\0" + content).hexdigest() == record["git_blob"], name)
        require(record["url"] == f"https://raw.githubusercontent.com/bochs-emu/Bochs/{pin}/bochs/cpu/softfloat3e/{name}", name)
    found = set()
    for target in (root / "sse-upstream").rglob("*"):
        require(not target.is_symlink() and (target.is_file() or target.is_dir()), target)
        if target.is_file():
            found.add(str(target.relative_to(root / "sse-upstream")))
    require(found == expected and len(found) == 15, (found - expected, expected - found))
    require(manifest["shared_ext80_manifest"] == "ext80-manifest.json", "shared conversion helpers")
    subprocess.run([sys.executable, str(repository / "tools/verify_x87_softfloat_vendor.py")], check=True)
    print(f"Pinned SSE extension: {len(found)} byte-identical files PASS")


if __name__ == "__main__":
    main()
