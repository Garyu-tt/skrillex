#!/usr/bin/env python3
"""Verify historical MMX ALU qualification; no execution or live HEAD claim."""
import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent
def read(name):
    return json.loads((ROOT / name).read_text(encoding="utf-8-sig"))
def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()
def require(value, message):
    if not value:
        raise SystemExit(message)
def commands(path, expected_count, field="returncode"):
    records = read(path)
    require(len(records) == expected_count, f"command count: {path}")
    for record in records:
        require(record[field] == 0, f"command failure: {path}/{record['name']}")
        for stream in ("stdout", "stderr"):
            file = ROOT / Path(path).parent / (record["name"] + "." + stream)
            require(file.is_file(), f"missing stream: {file}")
            digest = record.get(stream + "_sha256")
            if digest:
                require(sha(file) == digest, f"stream digest: {file}")
    return records

manifest = read("evidence-manifest.json")
require(manifest["schema"] == "p1-mmx-integer-alu-evidence-v1", "manifest schema")
files = manifest["files"]
actual = {str(p.relative_to(ROOT)) for p in ROOT.rglob("*") if p.is_file()
          and p.name != "evidence-manifest.json"}
require(set(files) == actual, "artifact inventory differs")
for name, record in files.items():
    path = ROOT / name
    require(path.stat().st_size == record["bytes"] and sha(path) == record["sha256"],
            f"artifact seal: {name}")

freeze = read("source-freeze.json")
for name in ("baseline", "candidate"):
    require(sha(ROOT / (name + ".patch")) == freeze[name + "_patch_sha256"],
            f"source patch seal: {name}")
require(freeze["files"]["source/x64_cpuid.c"] ==
        freeze["baseline_files"]["source/x64_cpuid.c"], "CPUID source changed")
require(read("arm/manifest.json") == freeze, "ARM source manifest differs")
require(read("arm/prepared.json")["source_sha256"] == freeze["files"], "ARM inputs")
driver = read("arm/driver-result.json")
require(driver["exit_code"] == 0 and not driver["physical_execution"], "ARM driver")
require(driver["donor_before"] == driver["donor_after"] == {
    "head": freeze["donor_commit"], "tree": freeze["donor_tree"], "status": ""},
    "donor was modified or differs")
commands("arm/qualification-01/commands.json", 16)
result = read("arm/qualification-01/result.json")
require(result["pass"] and result["commands"] == 16 and
        len(result["default_objects"]) == 2 and not result["physical_execution"],
        "ARM qualification result")

follow = read("arm-sse-followup/manifest.json")
require(follow["original_source_hashes"] == freeze["files"], "follow-up source")
require(sha(ROOT / "arm-sse-followup/fixture.patch") ==
        follow["fixture_patch_sha256"], "follow-up fixture patch")
receipt = read("arm-sse-followup/driver-result.json")
expected = dict(freeze["files"])
expected[follow["fixture"]] = follow["fixture_before_sha256"]
require(receipt["pass"] and receipt["commands"] == 4 and
        receipt["frozen_before"] == receipt["frozen_after"] == expected and
        receipt["fixture_after_sha256"] == follow["fixture_after_sha256"] and
        not receipt["physical_execution"], "follow-up input preservation")
commands("arm-sse-followup/qualification-01/commands.json", 4)
require("PASS (native AArch64)" in
        (ROOT / "arm-sse-followup/qualification-01/run-x64-system-sse-move.stdout").read_text(),
        "full SSE native AArch64 result absent")

commands("host/commands.json", 6)
commands("host/integration-final/commands.json", 5)
host = read("host/integration-final/result.json")
require(host["pass"] and host["fixture_sha256"] == follow["fixture_after_sha256"],
        "host final fixture identity")
failed = read("host/integration-first/commands.json")
require(len(failed) == 2 and failed[0]["returncode"] == 0 and
        failed[1]["returncode"] == -6, "historical stale-test failure absent")
require("bytes=0fefc0" in
        (ROOT / "host/integration-first/x64-system-sse-move.stderr").read_text(),
        "historical stale PXOR witness absent")

review = read("independent/result.json")
require(review["passed"] and review["unchanged_before_after"] and
        review["source_files"] == freeze["files"], "independent source review")
for record in review["commands"]:
    require(record["exit_code"] == 0, "independent command failure")
    for stream in ("stdout", "stderr"):
        file = ROOT / "independent" / (record["name"] + "." + stream)
        require(sha(file) == record[stream + "_sha256"], "independent stream seal")
require("1179648 packed cases" in (ROOT / "independent/word-oracle.stdout").read_text(),
        "independent word sweep absent")
require("126 cases" in (ROOT / "independent/priority.stdout").read_text(),
        "independent priority probe absent")

qualified = read("qualified-inputs.json")
digest = qualified["arithmetic_corpus_sha256"]
for name in ("host/run-x64-mmx-alu.stdout", "host/run-asan.stdout",
             "arm/qualification-01/run-native-oracle.stdout",
             "arm/qualification-01/run-x64-mmx-alu.stdout"):
    data = (ROOT / name).read_text()
    require("cases=89120" in data and digest in data and
            "reference PASS cases=19944" in data, f"corpus result: {name}")
require("native PASS cases=19944" in
        (ROOT / "arm/qualification-01/run-x64-mmx-alu.stdout").read_text(),
        "native AArch64 guest controls absent")
print(f"MMX INTEGER ALU EVIDENCE PASS: {len(files)} sealed artifacts; historical source qualification")
