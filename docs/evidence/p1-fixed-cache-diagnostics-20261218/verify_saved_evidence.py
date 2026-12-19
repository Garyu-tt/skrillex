#!/usr/bin/env python3
"""Verify saved hashes/claims only; no compiler, guest, network or device calls."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import tarfile

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def main():
    # Assertions are the evidence checks; optimized Python removes them.
    if not __debug__:
        raise SystemExit("Evidence verification requires assertions; run without -O or PYTHONOPTIMIZE.")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check-source", action="store_true")
    args = parser.parse_args()
    data = (HERE / "qualification.json").read_bytes()
    receipt = json.loads((HERE / "export-receipt.json").read_text())
    assert len(data) == receipt["qualification_bytes"] and sha(data) == receipt["qualification_sha256"]
    packet = json.loads(data)
    records = {}
    for rec in packet["records"]:
        raw = rec["text"].encode("utf-8")
        assert len(raw) == rec["bytes"] and sha(raw) == rec["sha256"], rec["path"]
        assert rec["path"] not in records
        records[rec["path"]] = rec
    assert len(records) == 57
    result = json.loads(records["qualification-01/result.json"]["text"])
    assert result["complete"] and result["pass"] and not result["physical_execution"]
    assert len(result["records"]) == 22
    for cmd in result["records"]:
        expected = 3 if cmd["name"] in ("cli-plain", "cli-stats", "cli-seeded") else 0
        assert cmd["exit_code"] == expected, cmd["name"]
        for stream in ("stdout", "stderr"):
            assert records[f"qualification-01/{cmd['name']}.{stream}"]["sha256"] == cmd[stream + "_sha256"]
    for assoc in (0, 1):
        for stream in ("stdout", "stderr"):
            assert records[f"qualification-01/control-{assoc}-0.{stream}"]["text"] == records[f"qualification-01/control-{assoc}-1.{stream}"]["text"]
        for enabled in (0, 1):
            text = records[f"qualification-01/control-{assoc}-{enabled}.stdout"]["text"]
            assert sum(line.startswith("case=") for line in text.splitlines()) == 24
    assert len(result["default_objects_byte_identical"]) == 3
    assert result["cli_aggregate_default_and_seed_redaction"]
    driver = json.loads(records["driver-result.json"]["text"])
    assert driver["exit_code"] == 0 and driver["donor_before"] == driver["donor_after"]
    seals = json.loads((HERE / "source-freeze.json").read_text())
    assert all(result["source_sha256"][name] == digest for name, digest in seals.items())
    if args.check_source:
        for name, digest in result["source_sha256"].items():
            assert sha((REPO / name).read_bytes()) == digest, name
    review = json.loads((HERE / "qualification-review.json").read_text())
    assert review["qualification_sha256"] == sha(data) and review["raw_records_verified"] == 57

    audit = HERE.parent / "p1-s31-cache-audit-20261218"
    manifest = json.loads((audit / "audit-packet.json").read_text())
    archived = (audit / "audit-packet.tgz").read_bytes()
    assert len(archived) == manifest["bytes"] and sha(archived) == manifest["sha256"]
    with tarfile.open(fileobj=io.BytesIO(archived), mode="r:gz") as tar:
        members = tar.getmembers()
        assert all(m.isfile() for m in members)
        payload = {m.name: tar.extractfile(m).read() for m in members}
    assert len(payload) == len(members) == manifest["files"]
    assert sha(payload["README.md"]) == manifest["report_sha256"]
    for name, info in json.loads(payload["MANIFEST.json"]).items():
        assert len(payload[name]) == info["bytes"] and sha(payload[name]) == info["sha256"]
    proof = json.loads((audit / "raw-late-point-confirmation.json").read_text())
    probes = (audit / "progress-probes.json").read_bytes()
    assert sha(probes) == proof["raw_probes_sha256"]
    selected = next(p for p in json.loads(probes)["probes"] if p["probe_number"] == proof["confirmed"]["probe"])
    assert proof["confirmed"]["raw_line"] in selected["text"].splitlines()
    old = json.loads(payload["inputs/operator-observation-155945.json"])["statistics"]
    assert all(int(proof["confirmed"]["fields"][k]) == value for k, value in old.items())
    print(json.dumps({"pass": True, "raw_records": 57, "command_pairs": 22,
                      "cases_per_configuration": 24, "source_checked": args.check_source,
                      "sealed_audit_members": len(payload), "later_raw_point_matches": True}))


if __name__ == "__main__":
    main()
