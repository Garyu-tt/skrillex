#!/usr/bin/env python3
"""Verify the ext80 extension and its unchanged shared SoftFloat sources."""
from __future__ import annotations

import hashlib
import json
from pathlib import Path, PurePosixPath
import subprocess
import sys


def require(condition: bool, detail: object) -> None:
    if not condition:
        raise ValueError(f"Ext80 source verification failed: {detail}")


def main() -> None:
    repository = Path(__file__).resolve().parents[1]
    root = repository / "third_party/bochs-softfloat3e"
    # Checking only leaf entries misses a symlink at the traversal root.
    manifest_path = root / "ext80-manifest.json"
    for path in (root.parent, root, root / "ext80-upstream", manifest_path):
        require(not path.is_symlink(), f"symlink {path}")
    manifest = json.loads(manifest_path.read_bytes())
    pin = "0fa85971024ed751d9660a3c9fdc56df07e6984b"
    require(manifest["upstream"] == "https://github.com/bochs-emu/Bochs", "repository")
    require(manifest["commit"] == pin and manifest["errors"] == [], "pin/errors")
    require(manifest["shared_manifest"] == "manifest.json", "shared source/license manifest")
    expected: set[str] = set()
    for record in manifest["files"]:
        name = record["path"]
        relative = PurePosixPath(name)
        require(not relative.is_absolute() and ".." not in relative.parts and
                str(relative) == name and name.endswith(".cc"), name)
        require(name not in expected, f"duplicate {name}")
        expected.add(name)
        path = root / "ext80-upstream" / name
        require(not path.is_symlink() and path.is_file(), name)
        content = path.read_bytes()
        require(len(content) == record["size"], name)
        require(hashlib.sha256(content).hexdigest() == record["sha256"], name)
        blob = b"blob " + str(len(content)).encode() + b"\0" + content
        require(hashlib.sha1(blob).hexdigest() == record["git_blob"], name)
        require(record["url"] == "https://raw.githubusercontent.com/bochs-emu/Bochs/"
                + pin + "/bochs/cpu/softfloat3e/" + name, name)
        require(b"Redistribution and use in source and binary forms" in content,
                f"retained license {name}")
    found = set()
    for path in (root / "ext80-upstream").rglob("*"):
        require(not path.is_symlink(), f"symlink {path}")
        require(path.is_file() or path.is_dir(), f"special file {path}")
        if path.is_file():
            found.add(str(path.relative_to(root / "ext80-upstream")))
    require(found == expected and len(expected) == 28, (found - expected, expected - found))
    subprocess.run([sys.executable, str(repository / "tools/verify_softfloat_vendor.py")], check=True)
    print("Pinned Bochs ext80 extension: 28 byte-identical files + 42 shared files PASS")


if __name__ == "__main__":
    main()
