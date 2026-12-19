#!/usr/bin/env python3
"""Verify the complete, byte-preserved and pinned upstream arithmetic subset."""
from __future__ import annotations

import hashlib
import json
from pathlib import Path, PurePosixPath


def require(condition: bool, detail: object) -> None:
    if not condition:
        raise ValueError(f"SoftFloat source verification failed: {detail}")


def load_manifest(path: Path):
    # JSON's default last-key-wins and NaN extensions are ambiguous evidence.
    def unique(pairs):
        result = {}
        for key, value in pairs:
            require(key not in result, f"duplicate manifest key {key}")
            result[key] = value
        return result

    def invalid_constant(value):
        raise ValueError(f"invalid manifest constant {value}")

    return json.loads(path.read_bytes(), object_pairs_hook=unique,
                      parse_constant=invalid_constant)


def main() -> None:
    root = Path(__file__).resolve().parents[1] / "third_party/bochs-softfloat3e"
    manifest = load_manifest(root / "manifest.json")
    commit = "0fa85971024ed751d9660a3c9fdc56df07e6984b"
    require(manifest["commit"] == commit and manifest["errors"] == [], "commit/errors")
    require(manifest["upstream"] == "https://github.com/bochs-emu/Bochs", "repository")
    expected: set[str] = set()
    for record in manifest["files"]:
        name = record["path"]
        relative = PurePosixPath(name)
        require(not relative.is_absolute() and ".." not in relative.parts, name)
        require(name not in expected, f"duplicate {name}")
        expected.add(name)
        path = root / "upstream" / name
        require(not path.is_symlink() and path.is_file(), name)
        content = path.read_bytes()
        require(len(content) == record["size"], name)
        require(hashlib.sha256(content).hexdigest() == record["sha256"], name)
        git_blob = b"blob " + str(len(content)).encode() + b"\0" + content
        require(hashlib.sha1(git_blob).hexdigest() == record["git_blob"], name)
        require(record["url"] == (
            "https://raw.githubusercontent.com/bochs-emu/Bochs/"
            + commit + "/bochs/cpu/softfloat3e/" + name
        ), name)
    found = set()
    for path in (root / "upstream").rglob("*"):
        require(not path.is_symlink(), f"symlink {path}")
        require(path.is_file() or path.is_dir(), f"special file {path}")
        if path.is_file():
            found.add(str(path.relative_to(root / "upstream")))
    require(found == expected, (found - expected, expected - found))
    require("COPYING.txt" in expected and len(expected) == 42, "source/license inventory")
    print(f"Pinned Bochs SoftFloat3e source: {len(expected)} byte-identical files PASS")


if __name__ == "__main__":
    main()
