#!/usr/bin/env python3
"""Verify historical MMX compare/pack/unpack evidence; optionally bind source."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath

ROOT = Path(__file__).resolve().parent
def require(value, message):
    if not value:
        raise SystemExit("MMX compare/pack/unpack evidence FAIL: " + message)
def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()
def safe(name):
    p = PurePosixPath(name)
    require(not p.is_absolute() and ".." not in p.parts and str(p) == name,
            "unsafe path: " + name)
    return p
def read(name):
    return json.loads((ROOT / safe(name)).read_text(encoding="utf-8-sig"))
def commands(path, count):
    records = read(path)
    require(len(records) == count, "command count: " + path)
    require(len({r["name"] for r in records}) == count, "duplicate command: " + path)
    for r in records:
        require(r["returncode"] == 0, "command failure: " + r["name"])
        for kind in ("stdout", "stderr"):
            p = ROOT / Path(path).parent / (r["name"] + "." + kind)
            require(sha(p) == r[kind + "_sha256"], "stream seal: " + str(p))
    return records

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--strict-source", action="store_true")
args = parser.parse_args()
manifest = read("evidence-manifest.json")
require(manifest["schema"] == "p1-mmx-compare-evidence-v1", "manifest schema")
actual = set()
for path in ROOT.rglob("*"):
    require(not path.is_symlink(), "symlink: " + str(path))
    if path.is_file() and path != ROOT / "evidence-manifest.json":
        actual.add(str(path.relative_to(ROOT)))
require(actual == set(manifest["files"]), "complete artifact inventory")
for name, record in manifest["files"].items():
    path = ROOT / safe(name)
    require(path.stat().st_size == record["bytes"] and sha(path) == record["sha256"],
            "artifact seal: " + name)

freeze = read("source-freeze.json")
require(freeze["candidate_commit"] == "8d3b2d7af2cbe5f7c614a98c42d7eda7c1c9a9e6" and
        freeze["base_commit"] == "fef2a1c868778eee21c735a48b9e924782edfc3d", "source identity")
for name in ("baseline", "candidate"):
    require(sha(ROOT / (name + ".patch")) == freeze[name + "_patch_sha256"],
            "source patch: " + name)
for name in ("source/x64_run.c", "source/x64_lift_internal.h", "source/x64_cpuid.c"):
    require(freeze["files"][name] == freeze["baseline_files"][name],
            "unchanged runtime/enum/CPUID contract: " + name)
if args.strict_source:
    repo = ROOT.parents[2]
    for name, digest in freeze["files"].items():
        require(sha(repo / safe(name)) == digest, "current source: " + name)

commands("host/commands.json", 8)
require(read("host/result.json")["pass"], "host result")
require(not (ROOT / "host/asan.stderr").read_bytes(), "sanitizer stderr")
require(read("arm/manifest.json") == freeze, "ARM manifest")
prepared = read("arm/prepared.json")
require(prepared["source_sha256"] == freeze["files"] and
        prepared["candidate_commit"] == freeze["candidate_commit"] and
        prepared["host_machine"] == "x86_64", "ARM prepared input identity")
driver = read("arm/driver-result.json")
require(driver["exit_code"] == 0 and not driver["physical_execution"] and
        driver["donor_before"] == driver["donor_after"] == freeze["donor_files"],
        "driver result and donor preservation")
commands("arm/qualification-01/commands.json", 18)
result = read("arm/qualification-01/result.json")
require(result["pass"] and result["commands"] == 18 and
        not result["physical_execution"] and
        {r["file"] for r in result["default_objects"]} == {"x64_run.c", "x64_lift.c"},
        "ARM result/default object pairs")

digest = "be25426e712b62b3be177d37236d9007d065ddd37670be85d8a4373c363b9604"
require(freeze["corpus_sha256"] == digest, "corpus identity")
for name, hardware in (("host/x64-mmx-compare-pack.stdout", True),
                       ("host/asan.stdout", True),
                       ("arm/qualification-01/run-native-oracle.stdout", True),
                       ("arm/qualification-01/run-x64-mmx-compare-pack.stdout", False)):
    text = (ROOT / name).read_text()
    require("cases=450816" in text and digest in text and
            "guest reference PASS cases=16890" in text, "corpus: " + name)
    if hardware:
        require("native=450816" in text and "135 probes; low unpack m32" in text,
                "native AMD64/footprint controls: " + name)
require("guest native PASS cases=16890" in
        (ROOT / "arm/qualification-01/run-x64-mmx-compare-pack.stdout").read_text(),
        "native AArch64 guest controls")
require("PASS (native AArch64)" in
        (ROOT / "arm/qualification-01/run-x64-system-sse-move.stdout").read_text(),
        "combined SSE native AArch64")
require("MMX ALU guest native PASS cases=19944" in
        (ROOT / "arm/qualification-01/run-x64-mmx-alu.stdout").read_text(),
        "previous MMX ALU native AArch64")

review = read("independent/result.json")
require(review["status"] == "PASS" and
        review["reviewed_commit"] == freeze["candidate_commit"] and
        review["source_before"] == review["source_after"] == freeze["files"] and
        not review["physical_execution"] and review["high_unpack_head_probes"] == 3,
        "independent source review")
independent = commands("independent/commands.json", 9)
require(len(independent) == review["commands"], "independent command count")
require("3145728" in (ROOT / "independent/dword-oracle.stdout").read_text(),
        "independent dword oracle")
require("105" in (ROOT / "independent/independent-controls.stdout").read_text() and
        "120" in (ROOT / "independent/independent-controls.stdout").read_text(),
        "independent combined-priority and physical-span controls")
require("all 3 fault with unreadable low32 and readable high32" in
        (ROOT / "independent/high-unpack-head.stdout").read_text(),
        "independent high-unpack head-guard probes")
print("MMX COMPARE/PACK/UNPACK EVIDENCE PASS: %d sealed artifacts; %s" %
      (len(manifest["files"]), "current source matches freeze" if args.strict_source
       else "historical source qualification"))
