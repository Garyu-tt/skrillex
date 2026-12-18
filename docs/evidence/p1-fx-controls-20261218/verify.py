#!/usr/bin/env python3
"""Verify historical FX input/results without pretending they are current HEAD."""
import hashlib
import json
from pathlib import Path, PurePosixPath


def require(value, detail):
    if not value:
        raise ValueError(f"FX evidence failed: {detail}")


def main():
    root = Path(__file__).resolve().parent
    manifest = json.loads((root / "manifest.json").read_bytes())
    seen = set()
    for name, record in manifest["files"].items():
        part = PurePosixPath(name)
        require(not part.is_absolute() and ".." not in part.parts, name)
        path = root / part
        require(not path.is_symlink() and path.is_file(), name)
        data = path.read_bytes()
        require(len(data) == record["bytes"], name)
        require(hashlib.sha256(data).hexdigest() == record["sha256"], name)
        seen.add(name)
    actual = {str(p.relative_to(root)) for p in root.rglob("*") if p.is_file()
              and p != root / "manifest.json"}
    require(seen == actual, "complete artifact inventory")
    arm = json.loads((root / "arm/qualification-01/result.json").read_bytes())
    driver = json.loads((root / "arm/driver-result.json").read_bytes())
    require(arm["pass"] is True and arm["commands"] == 18, "ARM checks")
    require(driver["exit_code"] == 0 and not driver["physical_execution"], "driver result")
    require(driver["donor_before"] == driver["donor_after"] and
            driver["donor_before"]["status"] == "", "immutable donor")
    for command in json.loads((root / "arm/qualification-01/commands.json").read_bytes()):
        require(command["returncode"] == 0, command["name"])
        for stream in ("stdout", "stderr"):
            data = (root / "arm/qualification-01" / (command["name"] + "." + stream)).read_bytes()
            require(hashlib.sha256(data).hexdigest() == command[stream + "_sha256"], command["name"])
    review = json.loads((root / "independent/result.json").read_bytes())
    require(review["passed"] and review["source_unchanged"], "independent review")
    frozen = json.loads((root / "host/source-freeze.json").read_bytes())
    require(all(frozen["files"][k] == v for k, v in review["source_inputs"].items()),
            "reviewed source freeze")
    require(hashlib.sha256((root / "host/candidate.patch").read_bytes()).hexdigest()
            == frozen["patch_sha256"], "source patch")
    print(f"FX state-controls evidence: {len(seen)} sealed artifacts, ARM and independent review PASS")


if __name__ == "__main__":
    main()
