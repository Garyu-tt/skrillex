#!/usr/bin/env python3
"""Verify historical masked-arithmetic evidence; optionally bind today's inputs."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import subprocess
import sys

from historical_source import load_source_snapshot

ROOT = Path(__file__).resolve().parents[1]
EVIDENCE = ROOT / "docs/evidence/p1-softfloat-foundation-20261218"
CORPUS = "e0d03f336e360e4e546ca67ae5bb5767eca6d6bbe517308328de3e0d415f5c3f"


def require(condition: bool, detail: object) -> None:
    if not condition:
        raise ValueError(f"SoftFloat evidence verification failed: {detail}")


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check_result(path: Path, oracle: bool) -> None:
    record = json.loads(path.read_text().strip().splitlines()[-1])
    require(record == {
        "masked_cases": 207360, "controls": 16, "concurrent_calls": 200000,
        "native_oracle": oracle, "corpus_sha256": CORPUS, "status": "PASS",
    }, path)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--strict-source", action="store_true",
                        help="also require the seven qualified input hashes in this checkout")
    args = parser.parse_args()
    manifest = json.loads((EVIDENCE / "evidence-manifest.json").read_bytes())
    require(manifest["schema"] == "p1-softfloat-evidence-v1", "schema")
    evidence_prefix = EVIDENCE.relative_to(ROOT).as_posix() + "/"
    source_records = {r["path"]: r for r in manifest["files"]
                      if not r["path"].startswith(evidence_prefix)}
    historical = load_source_snapshot(
        ROOT / "docs/evidence-sources/p1-softfloat-foundation-20261218.tar.gz",
        {name: r["sha256"] for name, r in source_records.items()},
        {name: r["size"] for name, r in source_records.items()})
    recorded = set()
    for record in manifest["files"]:
        name = record["path"]
        relative = PurePosixPath(name)
        require(not relative.is_absolute() and ".." not in relative.parts, name)
        require(name not in recorded, f"duplicate {name}")
        recorded.add(name)
        if name not in historical:
            path = ROOT / name
            require(not path.is_symlink() and path.is_file(), name)
            require(path.stat().st_size == record["size"], name)
            require(sha256(path) == record["sha256"], name)
    observed = {str(p.relative_to(ROOT)) for p in EVIDENCE.rglob("*") if p.is_file()
                and p.name != "evidence-manifest.json"}
    evidence_records = {n for n in recorded if n.startswith(str(EVIDENCE.relative_to(ROOT)) + "/")}
    require(observed == evidence_records, "complete evidence inventory")
    qualified = json.loads((EVIDENCE / "qualified-inputs.json").read_bytes())
    for name, digest in qualified["files"].items():
        require(hashlib.sha256(historical[name]).hexdigest() == digest, f"qualified source {name}")
        if args.strict_source:
            require(not (ROOT / name).is_symlink() and sha256(ROOT / name) == digest,
                    f"current qualified source {name}")
    subprocess.run([sys.executable, str(ROOT / "tools/verify_softfloat_vendor.py")], check=True)
    for name in ("host-oracle", "native-oracle", "ubsan-oracle"):
        check_result(EVIDENCE / (name + ".stdout"), True)
        require((EVIDENCE / (name + ".stderr")).stat().st_size == 0, name)
    commands = json.loads((EVIDENCE / "wsl/commands.json").read_bytes())
    require(len(commands) == 2, "WSL command count")
    for i, record in enumerate(commands):
        require(record["exit"] == 0, record)
        require(record["argv"][-1] == ("check-x86-softfloat-oracle" if i == 0
                                      else "check-x86-softfloat-aarch64"), record)
        for stream in ("stdout", "stderr"):
            path = EVIDENCE / "wsl" / f"{i}.{stream}"
            require(sha256(path) == record[stream + "_sha256"], path)
        check_result(EVIDENCE / "wsl" / f"{i}.stdout", i == 0)
    require((EVIDENCE / "wsl/audit-0.stdout").stat().st_size == 0,
            "undefined ARM symbols")
    for i in range(6):
        require((EVIDENCE / "wsl" / f"audit-{i}.stderr").stat().st_size == 0,
                "ARM audit stderr")
    review = json.loads((EVIDENCE / "independent-review.json").read_bytes())
    require(review["status"] == "PASS", "independent review")
    require(review["reviewer"] != "softfloat_recovery", "independent reviewer")
    for name, digest in review["source_sha256"].items():
        require(hashlib.sha256(historical[name]).hexdigest() == digest, f"reviewed source {name}")
    independent = json.loads((EVIDENCE / review["command_receipts"]).read_bytes())
    require(len(independent) == 1 and independent[0]["returncode"] == 0,
            "independent oracle receipt")
    check_result(EVIDENCE / "independent/build-oracle.stdout", True)
    require((EVIDENCE / "independent/build-oracle.stderr").stat().st_size == 0,
            "independent oracle stderr")
    print(f"Historical SoftFloat evidence PASS: {len(recorded)} sealed artifacts, "
          f"{len(historical)} historical source files, AMD64/ARM corpus and independent review; "
          "current vendor integrity checked separately; current qualified inputs="
          + ("original hashes match" if args.strict_source else "not bound"))


if __name__ == "__main__":
    main()
