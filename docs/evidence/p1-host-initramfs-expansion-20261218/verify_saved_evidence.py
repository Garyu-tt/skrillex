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


def require(condition, message):
    if not condition:
        raise SystemExit(message)


manifest = read("MANIFEST.json")
for entry in manifest["files"]:
    path = ROOT / entry["path"]
    require(path.resolve().is_relative_to(ROOT), "evidence check: path.resolve().is_relative_to(ROOT)")
    require(path.stat().st_size == entry["bytes"], "evidence check: path.stat().st_size == entry[\"bytes\"]")
    require(digest(path) == entry["sha256"], "artifact digest: " + entry["path"])

outputs = []
for version, count in ((1, 7), (2, 8)):
    prefix = f"raw/v{version}"
    for command in read(prefix + "/qualification.json"):
        require(command["returncode"] == 0, "evidence check: command[\"returncode\"] == 0")
        for stream in ("stdout", "stderr"):
            path = ROOT / prefix / (command["name"] + "." + stream)
            require(path.stat().st_size == command[stream + "_bytes"], "evidence check: path.stat().st_size == command[stream + \"_bytes\"]")
            require(digest(path) == command[stream + "_sha256"], "evidence check: digest(path) == command[stream + \"_sha256\"]")
    controls = (ROOT / prefix / "controls.stderr").read_text()
    require(f"Ran {count} tests" in controls and controls.rstrip().endswith("OK"), "evidence check: f\"Ran {count} tests\" in controls and controls.rstrip().endswith(\"OK\")")
    output = read(prefix + "/stock-output-01/manifest.json")
    require(output["source_unchanged_two_hash_passes"] and output["saved_output_verified"], "evidence check: output[\"source_unchanged_two_hash_passes\"] and output[\"saved_output_verified\"]")
    require(output["all_cpio_archive_bytes_and_order_preserved"], "evidence check: output[\"all_cpio_archive_bytes_and_order_preserved\"]")
    require(output["input_bytes"] == 19657493 and output["output_bytes"] == 38792704, "evidence check: output[\"input_bytes\"] == 19657493 and output[\"output_bytes\"] == 38792704")
    require(output["input_sha256"] == "6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863", "evidence check: output[\"input_sha256\"] == \"6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863\"")
    require(output["output_sha256"] == "fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874", "evidence check: output[\"output_sha256\"] == \"fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874\"")
    require(output["inserted_inter_archive_zero_bytes"] == 0 and output["gzip_members"] == 1, "evidence check: output[\"inserted_inter_archive_zero_bytes\"] == 0 and output[\"gzip_members\"] == 1")
    require(not output["physical_execution"] and not output["guest_files_extracted_or_repacked"], "evidence check: not output[\"physical_execution\"] and not output[\"guest_files_extracted_or_repacked\"]")
    require(output["requires_new_memory_admission"], "evidence check: output[\"requires_new_memory_admission\"]")
    outputs.append(output)
require(outputs[0]["cpio_archives"] == outputs[1]["cpio_archives"], "evidence check: outputs[0][\"cpio_archives\"] == outputs[1][\"cpio_archives\"]")

for entry in read("raw/v2/source-pins.json"):
    path = REPO / entry["path"]
    require(path.stat().st_size == entry["bytes"] and digest(path) == entry["sha256"], "evidence check: path.stat().st_size == entry[\"bytes\"] and digest(path) == entry[\"sha256\"]")

gzip = read("raw/v1/independent-gzip.json")
require(gzip["gzip_returncode"] == 0 and gzip["prefix_exact"] and gzip["suffix_exact"], "evidence check: gzip[\"gzip_returncode\"] == 0 and gzip[\"prefix_exact\"] and gzip[\"suffix_exact\"]")
require(gzip["output_sha256"] == outputs[1]["output_sha256"], "evidence check: gzip[\"output_sha256\"] == outputs[1][\"output_sha256\"]")
require(gzip["gzip_output_bytes"] == 27230720, "evidence check: gzip[\"gzip_output_bytes\"] == 27230720")
require(gzip["gzip_output_sha256"] == "043ec66b08d33ee9db3117829e119e5d1677da52b764b2ea3688775f4dd3baf2", "evidence check: gzip[\"gzip_output_sha256\"] == \"043ec66b08d33ee9db3117829e119e5d1677da52b764b2ea3688775f4dd3baf2\"")

bad = read("independent/fifo-negative.json")
fixed = read("independent/fifo-corrected.json")
require(bad["timed_out"] and not bad["output_exists"], "evidence check: bad[\"timed_out\"] and not bad[\"output_exists\"]")
require(bad["source_sha256"] == digest(ROOT / "raw/v1/tools/linux/prepare_stock_initramfs.py"), "evidence check: bad[\"source_sha256\"] == digest(ROOT / \"raw/v1/tools/linux/prepare_stock_initramfs.py\")")
require(not fixed["timed_out"] and fixed["exit_code"] == 2 and not fixed["output_exists"], "evidence check: not fixed[\"timed_out\"] and fixed[\"exit_code\"] == 2 and not fixed[\"output_exists\"]")
require(fixed["source_sha256"] == digest(REPO / "tools/linux/prepare_stock_initramfs.py"), "evidence check: fixed[\"source_sha256\"] == digest(REPO / \"tools/linux/prepare_stock_initramfs.py\")")

print(json.dumps({"passed": True, "sealed_artifacts": len(manifest["files"]),
                  "current_controls": 8, "fifo_before_after": "verified",
                  "stock_output_bytes": outputs[1]["output_bytes"],
                  "stock_output_sha256": outputs[1]["output_sha256"],
                  "physical_execution": False}, indent=2))
