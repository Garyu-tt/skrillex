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
    if not (path.resolve().is_relative_to(ROOT)):
        raise ValueError('evidence check failed: path.resolve().is_relative_to(ROOT)')
    if not (path.stat().st_size == entry["bytes"]):
        raise ValueError('evidence check failed: path.stat().st_size == entry["bytes"]')
    if not (digest(path) == entry["sha256"]):
        raise ValueError(entry["path"])

outputs = []
for version, count in ((1, 7), (2, 8)):
    prefix = f"raw/v{version}"
    for command in read(prefix + "/qualification.json"):
        if not (command["returncode"] == 0):
            raise ValueError('evidence check failed: command["returncode"] == 0')
        for stream in ("stdout", "stderr"):
            path = ROOT / prefix / (command["name"] + "." + stream)
            if not (path.stat().st_size == command[stream + "_bytes"]):
                raise ValueError('evidence check failed: path.stat().st_size == command[stream + "_bytes"]')
            if not (digest(path) == command[stream + "_sha256"]):
                raise ValueError('evidence check failed: digest(path) == command[stream + "_sha256"]')
    controls = (ROOT / prefix / "controls.stderr").read_text()
    if not (f"Ran {count} tests" in controls and controls.rstrip().endswith("OK")):
        raise ValueError('evidence check failed: f"Ran {count} tests" in controls and controls.rstrip().endswith("OK")')
    output = read(prefix + "/stock-output-01/manifest.json")
    if not (output["source_unchanged_two_hash_passes"] and output["saved_output_verified"]):
        raise ValueError('evidence check failed: output["source_unchanged_two_hash_passes"] and output["saved_output_verified"]')
    if not (output["all_cpio_archive_bytes_and_order_preserved"]):
        raise ValueError('evidence check failed: output["all_cpio_archive_bytes_and_order_preserved"]')
    if not (output["input_bytes"] == 19657493 and output["output_bytes"] == 38792704):
        raise ValueError('evidence check failed: output["input_bytes"] == 19657493 and output["output_bytes"] == 38792704')
    if not (output["input_sha256"] == "6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863"):
        raise ValueError('evidence check failed: output["input_sha256"] == "6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863"')
    if not (output["output_sha256"] == "fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874"):
        raise ValueError('evidence check failed: output["output_sha256"] == "fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874"')
    if not (output["inserted_inter_archive_zero_bytes"] == 0 and output["gzip_members"] == 1):
        raise ValueError('evidence check failed: output["inserted_inter_archive_zero_bytes"] == 0 and output["gzip_members"] == 1')
    if not (not output["physical_execution"] and not output["guest_files_extracted_or_repacked"]):
        raise ValueError('evidence check failed: not output["physical_execution"] and not output["guest_files_extracted_or_repacked"]')
    if not (output["requires_new_memory_admission"]):
        raise ValueError('evidence check failed: output["requires_new_memory_admission"]')
    outputs.append(output)
if not (outputs[0]["cpio_archives"] == outputs[1]["cpio_archives"]):
    raise ValueError('evidence check failed: outputs[0]["cpio_archives"] == outputs[1]["cpio_archives"]')

for entry in read("raw/v2/source-pins.json"):
    path = REPO / entry["path"]
    if not (path.stat().st_size == entry["bytes"] and digest(path) == entry["sha256"]):
        raise ValueError('evidence check failed: path.stat().st_size == entry["bytes"] and digest(path) == entry["sha256"]')

gzip = read("raw/v1/independent-gzip.json")
if not (gzip["gzip_returncode"] == 0 and gzip["prefix_exact"] and gzip["suffix_exact"]):
    raise ValueError('evidence check failed: gzip["gzip_returncode"] == 0 and gzip["prefix_exact"] and gzip["suffix_exact"]')
if not (gzip["output_sha256"] == outputs[1]["output_sha256"]):
    raise ValueError('evidence check failed: gzip["output_sha256"] == outputs[1]["output_sha256"]')
if not (gzip["gzip_output_bytes"] == 27230720):
    raise ValueError('evidence check failed: gzip["gzip_output_bytes"] == 27230720')
if not (gzip["gzip_output_sha256"] == "043ec66b08d33ee9db3117829e119e5d1677da52b764b2ea3688775f4dd3baf2"):
    raise ValueError('evidence check failed: gzip["gzip_output_sha256"] == "043ec66b08d33ee9db3117829e119e5d1677da52b764b2ea3688775f4dd3baf2"')

bad = read("independent/fifo-negative.json")
fixed = read("independent/fifo-corrected.json")
if not (bad["timed_out"] and not bad["output_exists"]):
    raise ValueError('evidence check failed: bad["timed_out"] and not bad["output_exists"]')
if not (bad["source_sha256"] == digest(ROOT / "raw/v1/tools/linux/prepare_stock_initramfs.py")):
    raise ValueError('evidence check failed: bad["source_sha256"] == digest(ROOT / "raw/v1/tools/linux/prepare_stock_initramfs.py")')
if not (not fixed["timed_out"] and fixed["exit_code"] == 2 and not fixed["output_exists"]):
    raise ValueError('evidence check failed: not fixed["timed_out"] and fixed["exit_code"] == 2 and not fixed["output_exists"]')
if not (fixed["source_sha256"] == digest(REPO / "tools/linux/prepare_stock_initramfs.py")):
    raise ValueError('evidence check failed: fixed["source_sha256"] == digest(REPO / "tools/linux/prepare_stock_initramfs.py")')

print(json.dumps({"passed": True, "sealed_artifacts": len(manifest["files"]),
                  "current_controls": 8, "fifo_before_after": "verified",
                  "stock_output_bytes": outputs[1]["output_bytes"],
                  "stock_output_sha256": outputs[1]["output_sha256"],
                  "physical_execution": False}, indent=2))
