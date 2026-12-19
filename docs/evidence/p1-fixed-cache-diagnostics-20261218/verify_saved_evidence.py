#!/usr/bin/env python3
"""Verify saved hashes/claims only; no compiler, guest, network or device calls."""
import argparse
import hashlib
import io
import json
import re
from pathlib import Path
import tarfile

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check-source", action="store_true")
    args = parser.parse_args()
    data = (HERE / "qualification.json").read_bytes()
    receipt = json.loads((HERE / "export-receipt.json").read_text())
    require(len(data) == receipt["qualification_bytes"] and sha(data) == receipt["qualification_sha256"], 'Evidence check failed: len(data) == receipt["qualification_bytes"] and sha(data) == receipt["qualification_sha256"]')
    packet = json.loads(data)
    records = {}
    for rec in packet["records"]:
        raw = rec["text"].encode("utf-8")
        require(len(raw) == rec["bytes"] and sha(raw) == rec["sha256"], rec["path"])
        require(rec["path"] not in records, 'Evidence check failed: rec["path"] not in records')
        records[rec["path"]] = rec
    require(len(records) == 57, 'Evidence check failed: len(records) == 57')
    result = json.loads(records["qualification-01/result.json"]["text"])
    require(result["complete"] and result["pass"] and not result["physical_execution"], 'Evidence check failed: result["complete"] and result["pass"] and not result["physical_execution"]')
    require(len(result["records"]) == 22, 'Evidence check failed: len(result["records"]) == 22')
    expected_names = {"compiler", "qemu", "numeric-build", "numeric",
                      "cli-build", "cli-plain", "cli-stats", "cli-seeded"}
    expected_names.update(f"control-{assoc}-{enabled}{suffix}"
                          for assoc in (0, 1) for enabled in (0, 1)
                          for suffix in ("", "-build"))
    expected_names.update(f"default-object-{obj}-{variant}"
                          for obj in ("x64_run", "replay", "replay_system")
                          for variant in ("baseline", "candidate"))
    names = [cmd["name"] for cmd in result["records"]]
    require(len(names) == len(expected_names) and set(names) == expected_names,
            "Invalid command coverage: missing, unknown or duplicate command")
    for cmd in result["records"]:
        expected = 3 if cmd["name"] in ("cli-plain", "cli-stats", "cli-seeded") else 0
        require(cmd["exit_code"] == expected, cmd["name"])
        for stream in ("stdout", "stderr"):
            require(records[f"qualification-01/{cmd['name']}.{stream}"]["sha256"] == cmd[stream + "_sha256"], 'Evidence check failed: records[f"qualification-01/{cmd[\'name\']}.{stream}"]["sha256"] == cmd[stream + "_sha256"]')
    for assoc in (0, 1):
        for stream in ("stdout", "stderr"):
            require(records[f"qualification-01/control-{assoc}-0.{stream}"]["text"] == records[f"qualification-01/control-{assoc}-1.{stream}"]["text"], 'Evidence check failed: records[f"qualification-01/control-{assoc}-0.{stream}"]["text"] == records[f"qualification-01/control-{assoc}-1.{stream}"]["text"]')
        for enabled in (0, 1):
            text = records[f"qualification-01/control-{assoc}-{enabled}.stdout"]["text"]
            require(sum(line.startswith("case=") for line in text.splitlines()) == 24, 'Evidence check failed: sum(line.startswith("case=") for line in text.splitlines()) == 24')
    # The three claimed equal object pairs must be the independently read-back
    # AArch64 objects, not merely three arbitrary records.
    paths = {"source/x64_run.c": "x64_run",
             "tools/linux/replay.c": "replay",
             "tools/linux/replay_system.c": "replay_system"}
    objects = result["default_objects_byte_identical"]
    require(type(objects) is list and len(objects) == len(paths), "Invalid object parity count")
    by_path = {}
    for obj in objects:
        require(type(obj) is dict and set(obj) == {"path", "bytes", "sha256"} and
                type(obj["path"]) is str and obj["path"] in paths and obj["path"] not in by_path and
                type(obj["bytes"]) is int and obj["bytes"] > 0 and
                type(obj["sha256"]) is str and re.fullmatch(r"[0-9a-f]{64}", obj["sha256"]),
                "Invalid object parity identity")
        by_path[obj["path"]] = obj
    readback = json.loads((HERE / "aarch64-objects-readback.json").read_text())
    expected = {f"{name}-{variant}": {"bytes": by_path[path]["bytes"],
                                     "sha256": by_path[path]["sha256"]}
                for path, name in paths.items() for variant in ("baseline", "candidate")}
    require(type(readback) is list and len(readback) == len(expected),
            "Invalid object parity readback count")
    seen = set()
    for record in readback:
        require(type(record) is dict and set(record) == {"name", "bytes", "sha256"} and
                type(record["name"]) is str and record["name"] in expected and
                record["name"] not in seen and type(record["bytes"]) is int and
                {"bytes": record["bytes"], "sha256": record["sha256"]} == expected[record["name"]],
                "Invalid object parity readback binding")
        seen.add(record["name"])
    require(result["cli_aggregate_default_and_seed_redaction"], 'Evidence check failed: result["cli_aggregate_default_and_seed_redaction"]')
    driver = json.loads(records["driver-result.json"]["text"])
    require(driver["exit_code"] == 0 and driver["donor_before"] == driver["donor_after"], 'Evidence check failed: driver["exit_code"] == 0 and driver["donor_before"] == driver["donor_after"]')
    seals = json.loads((HERE / "source-freeze.json").read_text())
    require(all(result["source_sha256"][name] == digest for name, digest in seals.items()), 'Evidence check failed: all(result["source_sha256"][name] == digest for name, digest in seals.items())')
    if args.check_source:
        for name, digest in result["source_sha256"].items():
            require(sha((REPO / name).read_bytes()) == digest, name)
    review = json.loads((HERE / "qualification-review.json").read_text())
    require(review["qualification_sha256"] == sha(data) and review["raw_records_verified"] == 57, 'Evidence check failed: review["qualification_sha256"] == sha(data) and review["raw_records_verified"] == 57')

    audit = HERE.parent / "p1-s31-cache-audit-20261218"
    manifest = json.loads((audit / "audit-packet.json").read_text())
    archived = (audit / "audit-packet.tgz").read_bytes()
    require(len(archived) == manifest["bytes"] and sha(archived) == manifest["sha256"], 'Evidence check failed: len(archived) == manifest["bytes"] and sha(archived) == manifest["sha256"]')
    with tarfile.open(fileobj=io.BytesIO(archived), mode="r:gz") as tar:
        members = tar.getmembers()
        require(all(m.isfile() for m in members), 'Evidence check failed: all(m.isfile() for m in members)')
        payload = {m.name: tar.extractfile(m).read() for m in members}
    require(len(payload) == len(members) == manifest["files"], 'Evidence check failed: len(payload) == len(members) == manifest["files"]')
    require(sha(payload["README.md"]) == manifest["report_sha256"], 'Evidence check failed: sha(payload["README.md"]) == manifest["report_sha256"]')
    for name, info in json.loads(payload["MANIFEST.json"]).items():
        require(len(payload[name]) == info["bytes"] and sha(payload[name]) == info["sha256"], 'Evidence check failed: len(payload[name]) == info["bytes"] and sha(payload[name]) == info["sha256"]')
    proof = json.loads((audit / "raw-late-point-confirmation.json").read_text())
    probes = (audit / "progress-probes.json").read_bytes()
    require(sha(probes) == proof["raw_probes_sha256"], 'Evidence check failed: sha(probes) == proof["raw_probes_sha256"]')
    selected = next(p for p in json.loads(probes)["probes"] if p["probe_number"] == proof["confirmed"]["probe"])
    require(proof["confirmed"]["raw_line"] in selected["text"].splitlines(), 'Evidence check failed: proof["confirmed"]["raw_line"] in selected["text"].splitlines()')
    old = json.loads(payload["inputs/operator-observation-155945.json"])["statistics"]
    require(all(int(proof["confirmed"]["fields"][k]) == value for k, value in old.items()), 'Evidence check failed: all(int(proof["confirmed"]["fields"][k]) == value for k, value in old.items())')
    print(json.dumps({"pass": True, "raw_records": 57, "command_pairs": 22,
                      "cases_per_configuration": 24, "source_checked": args.check_source,
                      "sealed_audit_members": len(payload), "later_raw_point_matches": True}))


if __name__ == "__main__":
    main()
