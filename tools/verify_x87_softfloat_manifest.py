#!/usr/bin/env python3
"""Strict ext80 manifest metadata preflight, followed by the frozen vendor verifier."""
import json
from pathlib import Path
import subprocess
import sys


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate JSON key: {key}")
        result[key] = value
    return result


def main():
    root = Path(__file__).resolve().parents[1]
    manifest = json.loads((root / "third_party/bochs-softfloat3e/ext80-manifest.json").read_bytes(),
                          object_pairs_hook=unique_object)
    for record in manifest["files"]:
        if type(record["size"]) is not int or record["size"] < 0:
            raise ValueError(f"invalid integer source size: {record['path']}")
    subprocess.run([sys.executable, "-B", str(root / "tools/verify_x87_softfloat_vendor.py")], check=True)


if __name__ == "__main__":
    main()
