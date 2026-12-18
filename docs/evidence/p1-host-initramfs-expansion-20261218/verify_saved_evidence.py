#!/usr/bin/env python3
"""Verify saved receipts and current qualified source; does not execute guests."""
import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent
REPO = ROOT.parents[2]


def read(name):
    return json.loads((ROOT / name).read_bytes())


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


manifest = read("MANIFEST.json")
for entry in manifest["files"]:
    path = ROOT / entry["path"]
    assert path.resolve().is_relative_to(ROOT)
    assert path.stat().st_size == entry["bytes"]
    assert digest(path) == entry["sha256"], entry["path"]

outputs = []
for version, count in ((1, 7), (2, 8)):
    prefix = f"raw/v{version}"
    for command in read(prefix + "/qualification.json"):
        assert command["returncode"] == 0
        for stream in ("stdout", "stderr"):
            path = ROOT / prefix / (command["name"] + "." + stream)
            assert path.stat().st_size == command[stream + "_bytes"]
            assert digest(path) == command[stream + "_sha256"]
    controls = (ROOT / prefix / "controls.stderr").read_text()
    assert f"Ran {count} tests" in controls and controls.rstrip().endswith("OK")
    output = read(prefix + "/stock-output-01/manifest.json")
    assert output["source_unchanged_two_hash_passes"] and output["saved_output_verified"]
    assert output["all_cpio_archive_bytes_and_order_preserved"]
    assert output["input_bytes"] == 19657493 and output["output_bytes"] == 38792704
    assert output["input_sha256"] == "6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863"
    assert output["output_sha256"] == "fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874"
    assert output["inserted_inter_archive_zero_bytes"] == 0 and output["gzip_members"] == 1
    assert not output["physical_execution"] and not output["guest_files_extracted_or_repacked"]
    assert output["requires_new_memory_admission"]
    outputs.append(output)
assert outputs[0]["cpio_archives"] == outputs[1]["cpio_archives"]

for entry in read("raw/v2/source-pins.json"):
    path = REPO / entry["path"]
    assert path.stat().st_size == entry["bytes"] and digest(path) == entry["sha256"]

gzip = read("raw/v1/independent-gzip.json")
assert gzip["gzip_returncode"] == 0 and gzip["prefix_exact"] and gzip["suffix_exact"]
assert gzip["output_sha256"] == outputs[1]["output_sha256"]
assert gzip["gzip_output_bytes"] == 27230720
assert gzip["gzip_output_sha256"] == "043ec66b08d33ee9db3117829e119e5d1677da52b764b2ea3688775f4dd3baf2"

bad = read("independent/fifo-negative.json")
fixed = read("independent/fifo-corrected.json")
assert bad["timed_out"] and not bad["output_exists"]
assert bad["source_sha256"] == digest(ROOT / "raw/v1/tools/linux/prepare_stock_initramfs.py")
assert not fixed["timed_out"] and fixed["exit_code"] == 2 and not fixed["output_exists"]
assert fixed["source_sha256"] == digest(REPO / "tools/linux/prepare_stock_initramfs.py")

print(json.dumps({"passed": True, "sealed_artifacts": len(manifest["files"]),
                  "current_controls": 8, "fifo_before_after": "verified",
                  "stock_output_bytes": outputs[1]["output_bytes"],
                  "stock_output_sha256": outputs[1]["output_sha256"],
                  "physical_execution": False}, indent=2))
