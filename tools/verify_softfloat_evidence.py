#!/usr/bin/env python3
"""Verify the sealed masked-arithmetic qualification inputs and raw results."""
from __future__ import annotations

import hashlib
import json
from pathlib import Path, PurePosixPath
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
EVIDENCE = ROOT / "docs/evidence/p1-softfloat-foundation-20261218"
CORPUS = "e0d03f336e360e4e546ca67ae5bb5767eca6d6bbe517308328de3e0d415f5c3f"


def require(condition: bool, detail: object) -> None:
    if not condition:
        raise ValueError(f"SoftFloat evidence verification failed: {detail}")


def strict_json(raw: str | bytes) -> object:
    def unique_object(pairs: list[tuple[str, object]]) -> dict[str, object]:
        result = {}
        for key, value in pairs:
            require(key not in result, f"duplicate JSON key {key!r}")
            result[key] = value
        return result

    def reject_constant(value: str) -> object:
        raise ValueError(f"non-JSON numeric constant {value!r}")

    return json.loads(raw, object_pairs_hook=unique_object,
                      parse_constant=reject_constant)


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check_result(path: Path, oracle: bool) -> None:
    record = strict_json(path.read_text().strip().splitlines()[-1])
    expected = {
        "masked_cases": 207360, "controls": 16, "concurrent_calls": 200000,
        "native_oracle": oracle, "corpus_sha256": CORPUS, "status": "PASS",
    }
    require(isinstance(record, dict) and record.keys() == expected.keys() and
            all(type(record[key]) is type(value) and record[key] == value
                for key, value in expected.items()), path)


def main() -> None:
    manifest = strict_json((EVIDENCE / "evidence-manifest.json").read_bytes())
    require(manifest["schema"] == "p1-softfloat-evidence-v1", "schema")
    recorded = set()
    for record in manifest["files"]:
        name = record["path"]
        relative = PurePosixPath(name)
        require(not relative.is_absolute() and ".." not in relative.parts, name)
        require(name not in recorded, f"duplicate {name}")
        recorded.add(name)
        path = ROOT / name
        require(not path.is_symlink() and path.is_file(), name)
        require(path.stat().st_size == record["size"], name)
        require(sha256(path) == record["sha256"], name)
    observed = {str(p.relative_to(ROOT)) for p in EVIDENCE.rglob("*") if p.is_file()
                and p.name != "evidence-manifest.json"}
    evidence_records = {n for n in recorded if n.startswith(str(EVIDENCE.relative_to(ROOT)) + "/")}
    require(observed == evidence_records, "complete evidence inventory")
    qualified = strict_json((EVIDENCE / "qualified-inputs.json").read_bytes())
    for name, digest in qualified["files"].items():
        require(sha256(ROOT / name) == digest, f"qualified source {name}")
    subprocess.run([sys.executable, str(ROOT / "tools/verify_softfloat_vendor.py")], check=True)
    for name in ("host-oracle", "native-oracle", "ubsan-oracle"):
        check_result(EVIDENCE / (name + ".stdout"), True)
        require((EVIDENCE / (name + ".stderr")).stat().st_size == 0, name)
    commands = strict_json((EVIDENCE / "wsl/commands.json").read_bytes())
    require(len(commands) == 2, "WSL command count")
    for i, record in enumerate(commands):
        require(type(record["exit"]) is int and record["exit"] == 0, record)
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
    review = strict_json((EVIDENCE / "independent-review.json").read_bytes())
    require(review["status"] == "PASS", "independent review")
    require(review["reviewer"] != "softfloat_recovery", "independent reviewer")
    for name, digest in review["source_sha256"].items():
        require(sha256(ROOT / name) == digest, f"reviewed source {name}")
    independent = strict_json((EVIDENCE / review["command_receipts"]).read_bytes())
    require(len(independent) == 1 and type(independent[0]["returncode"]) is int
            and independent[0]["returncode"] == 0,
            "independent oracle receipt")
    check_result(EVIDENCE / "independent/build-oracle.stdout", True)
    require((EVIDENCE / "independent/build-oracle.stderr").stat().st_size == 0,
            "independent oracle stderr")
    print(f"SoftFloat evidence: {len(recorded)} sealed artifacts, AMD64/ARM corpus and independent review PASS")


if __name__ == "__main__":
    main()
