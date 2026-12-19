#!/usr/bin/env python3
"""Verify saved receipts and current qualified source; does not execute guests."""
import hashlib
import json
import math
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent
REPO = ROOT.parents[2]


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, "duplicate JSON key: " + key)
        result[key] = value
    return result


def regular_file(root, name):
    path = root / name
    current = root
    for part in Path(name).parts:
        current = current / part
        require(not current.is_symlink(), "expected regular non-symlink file: " + str(name))
    require(path.is_file() and path.resolve().is_relative_to(root),
            "expected regular non-symlink file: " + str(name))
    return path


def read(name):
    def finite_float(token):
        value = float(token)
        require(math.isfinite(value), name + ": nonfinite JSON number")
        return value
    def reject_constant(token):
        raise SystemExit(name + ": nonfinite JSON constant " + token)
    return json.loads(regular_file(ROOT, name).read_bytes(), object_pairs_hook=unique_object,
                      parse_float=finite_float, parse_constant=reject_constant)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def exact_int(value, expected):
    require(type(value) is int, "receipt field must be an integer")
    return value == expected


# This is a sealed, fixed historical packet, not a generic manifest reader.
# A shortened or duplicated inventory must not silently reduce qualification.
REQUIRED_EVIDENCE = {
    f"raw/v{version}/{name}"
    for version in (1, 2)
    for name in ("qualification.json", "controls.stdout", "controls.stderr",
                 "stock-expand.stdout", "stock-expand.stderr",
                 "stock-output-01/manifest.json")
} | {
    "raw/v1/independent-gzip.json",
    "raw/v1/tools/linux/prepare_stock_initramfs.py",
    "raw/v2/source-pins.json",
    "independent/fifo-negative.json", "independent/fifo-corrected.json",
    "independent/REVIEW.md", "independent/review.json",
}
REQUIRED_SOURCES = {"tools/linux/prepare_stock_initramfs.py",
                    "tests/test_stock_initramfs.py"}


def require_inventory(entries, expected, label):
    require(type(entries) is list, label + ": expected list")
    seen = set()
    for entry in entries:
        require(type(entry) is dict and set(entry) == {"path", "bytes", "sha256"},
                label + ": invalid entry")
        path = entry["path"]
        require(type(path) is str and path in expected and path not in seen,
                label + ": unexpected or duplicate path")
        require(type(entry["bytes"]) is int and entry["bytes"] >= 0,
                label + ": invalid byte count")
        sha = entry["sha256"]
        require(type(sha) is str and len(sha) == 64
                and all(c in "0123456789abcdef" for c in sha),
                label + ": invalid SHA-256")
        seen.add(path)
    require(seen == expected, label + ": incomplete inventory")


manifest = read("MANIFEST.json")
require(type(manifest) is dict and manifest.get("schema") ==
        "p1-initramfs-expansion-export-v1", "unexpected manifest schema")
require_inventory(manifest["files"], REQUIRED_EVIDENCE, "evidence")
for entry in manifest["files"]:
    path = regular_file(ROOT, entry["path"])
    require(path.resolve().is_relative_to(ROOT), "evidence check: path.resolve().is_relative_to(ROOT)")
    require(path.stat().st_size == entry["bytes"], "evidence check: path.stat().st_size == entry[\"bytes\"]")
    require(digest(path) == entry["sha256"], "artifact digest: " + entry["path"])

# Fixed historical packet: agreeing receipts are not sufficient if both
# omit, reorder, or misdescribe the original archives.
EXPECTED_ARCHIVES = (
    (11561688, "24d915add059921e30adda2dc02b19e6e70ba4191cce352624a47a7da584dd5b", 261),
    (27230308, "42190090694fb8d816e596f17f462692f4f13f820630b318038dad915f2fb46f", 267),
)
EXPECTED_SEQUENCE = "d4a2dac8841a31c0d9a211b9e9d9dcff9968724cae249238ec4083788a47927b"


def require_archive_receipt(output):
    records = output.get("cpio_archives")
    require(type(records) is list and len(records) == len(EXPECTED_ARCHIVES),
            "archive receipt: expected exactly two CPIO archives")
    for record, (size, sha, count) in zip(records, EXPECTED_ARCHIVES):
        require(type(record) is dict and set(record) ==
                {"bytes", "sha256", "entries_including_trailer"},
                "archive receipt: invalid fields")
        require(exact_int(record["bytes"], size) and record["sha256"] == sha
                and exact_int(record["entries_including_trailer"], count),
                "archive receipt: unexpected archive identity or order")
    require(output.get("archive_sequence_sha256") == EXPECTED_SEQUENCE,
            "archive receipt: unexpected sequence digest")


outputs = []
for version, count in ((1, 7), (2, 8)):
    prefix = f"raw/v{version}"
    commands = read(prefix + "/qualification.json")
    require(type(commands) is list and len(commands) == 2,
            "qualification: expected two command receipts")
    seen = set()
    for command in commands:
        require(type(command) is dict and type(command.get("name")) is str
                and command["name"] in {"controls", "stock-expand"}
                and command["name"] not in seen, "qualification: invalid or duplicate command")
        seen.add(command["name"])
        require(type(command.get("returncode")) is int, "qualification: non-integer returncode")
        require(command["returncode"] == 0, "evidence check: command[\"returncode\"] == 0")
        for stream in ("stdout", "stderr"):
            path = ROOT / prefix / (command["name"] + "." + stream)
            require(exact_int(command[stream + "_bytes"], path.stat().st_size), "evidence check: path.stat().st_size == command[stream + \"_bytes\"]")
            require(digest(path) == command[stream + "_sha256"], "evidence check: digest(path) == command[stream + \"_sha256\"]")
    controls = (ROOT / prefix / "controls.stderr").read_text()
    names = {
        "test_bad_gzip_crc_length_truncation_and_trailing_data",
        "test_concatenated_gzip_and_trailer_boundaries",
        "test_cpio_metadata_and_extent_validation",
        "test_exact_cap_and_decompression_bomb_bound",
        "test_exact_single_and_mixed_archives",
        "test_immutable_source_and_exclusive_output",
        "test_padding_is_added_only_between_archive_spans",
    }
    if version == 2:
        names.add("test_fifo_refused_without_waiting_for_a_writer")
    lines = controls.splitlines()
    expected = {f"{name} (__main__.ExpansionTests.{name}) ... ok" for name in names}
    require(len(lines) == count + 5 and set(lines[:count]) == expected
            and lines[count:count + 2] == ["", "-" * 70]
            and re.fullmatch(rf"Ran {count} tests in [0-9]+[.][0-9]+s", lines[count + 2])
            and lines[count + 3:] == ["", "OK"],
            "control log: expected exact successful historical test inventory")
    output = read(prefix + "/stock-output-01/manifest.json")
    require(output["source_unchanged_two_hash_passes"] is True and output["saved_output_verified"] is True, "evidence check: output[\"source_unchanged_two_hash_passes\"] and output[\"saved_output_verified\"]")
    require(output["all_cpio_archive_bytes_and_order_preserved"] is True, "evidence check: output[\"all_cpio_archive_bytes_and_order_preserved\"]")
    require(exact_int(output["input_bytes"], 19657493) and exact_int(output["output_bytes"], 38792704), "evidence check: output[\"input_bytes\"] == 19657493 and output[\"output_bytes\"] == 38792704")
    require(output["input_sha256"] == "6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863", "evidence check: output[\"input_sha256\"] == \"6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863\"")
    require(output["output_sha256"] == "fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874", "evidence check: output[\"output_sha256\"] == \"fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874\"")
    require(exact_int(output["inserted_inter_archive_zero_bytes"], 0) and exact_int(output["gzip_members"], 1), "evidence check: output[\"inserted_inter_archive_zero_bytes\"] == 0 and output[\"gzip_members\"] == 1")
    require(output["physical_execution"] is False and output["guest_files_extracted_or_repacked"] is False, "evidence check: not output[\"physical_execution\"] and not output[\"guest_files_extracted_or_repacked\"]")
    require(output["requires_new_memory_admission"] is True, "evidence check: output[\"requires_new_memory_admission\"]")
    require_archive_receipt(output)
    summary = read(prefix + "/stock-expand.stdout")
    summary_fields = {"input_sha256", "output_sha256", "input_bytes",
                      "output_bytes", "gzip_members", "saved_output_verified"}
    require(type(summary) is dict and set(summary) == summary_fields,
            "stock expansion stdout: invalid fields")
    require(all(type(summary[key]) is type(output[key]) and summary[key] == output[key]
                for key in summary_fields), "stock expansion stdout: receipt mismatch")
    outputs.append(output)
require(outputs[0]["cpio_archives"] == outputs[1]["cpio_archives"], "evidence check: outputs[0][\"cpio_archives\"] == outputs[1][\"cpio_archives\"]")

source_pins = read("raw/v2/source-pins.json")
require_inventory(source_pins, REQUIRED_SOURCES, "source pins")
for entry in source_pins:
    path = regular_file(REPO, entry["path"])
    require(path.stat().st_size == entry["bytes"] and digest(path) == entry["sha256"], "evidence check: path.stat().st_size == entry[\"bytes\"] and digest(path) == entry[\"sha256\"]")

gzip = read("raw/v1/independent-gzip.json")
require(exact_int(gzip["gzip_returncode"], 0) and gzip["prefix_exact"] is True and gzip["suffix_exact"] is True, "evidence check: gzip[\"gzip_returncode\"] == 0 and gzip[\"prefix_exact\"] and gzip[\"suffix_exact\"]")
require(gzip["output_sha256"] == outputs[1]["output_sha256"], "evidence check: gzip[\"output_sha256\"] == outputs[1][\"output_sha256\"]")
require(exact_int(gzip["gzip_output_bytes"], 27230720), "evidence check: gzip[\"gzip_output_bytes\"] == 27230720")
require(gzip["gzip_output_sha256"] == "043ec66b08d33ee9db3117829e119e5d1677da52b764b2ea3688775f4dd3baf2", "evidence check: gzip[\"gzip_output_sha256\"] == \"043ec66b08d33ee9db3117829e119e5d1677da52b764b2ea3688775f4dd3baf2\"")

bad = read("independent/fifo-negative.json")
fixed = read("independent/fifo-corrected.json")
require(bad["timed_out"] is True and bad["output_exists"] is False, "evidence check: bad[\"timed_out\"] and not bad[\"output_exists\"]")
require(bad["source_sha256"] == digest(ROOT / "raw/v1/tools/linux/prepare_stock_initramfs.py"), "evidence check: bad[\"source_sha256\"] == digest(ROOT / \"raw/v1/tools/linux/prepare_stock_initramfs.py\")")
require(fixed["timed_out"] is False and exact_int(fixed["exit_code"], 2) and fixed["output_exists"] is False, "evidence check: not fixed[\"timed_out\"] and fixed[\"exit_code\"] == 2 and not fixed[\"output_exists\"]")
require(fixed["source_sha256"] == digest(REPO / "tools/linux/prepare_stock_initramfs.py"), "evidence check: fixed[\"source_sha256\"] == digest(REPO / \"tools/linux/prepare_stock_initramfs.py\")")

print(json.dumps({"passed": True, "sealed_artifacts": len(manifest["files"]),
                  "current_controls": 8, "fifo_before_after": "verified",
                  "stock_output_bytes": outputs[1]["output_bytes"],
                  "stock_output_sha256": outputs[1]["output_sha256"],
                  "physical_execution": False}, indent=2))
