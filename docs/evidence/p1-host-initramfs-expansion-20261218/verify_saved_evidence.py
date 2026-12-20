#!/usr/bin/env python3
"""Verify saved receipts and current qualified source; does not execute guests."""
from datetime import datetime, timedelta
import hashlib
import json
import math
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent
REPO = ROOT.parents[2]


def regular_path(path):
    # Receipts identify files at these exact paths, not aliases elsewhere.
    # This is a static checkout check, not protection against concurrent writes.
    require(path.is_file() and not path.is_symlink() and path.resolve() == path,
            "expected regular non-redirected file: " + str(path))
    return path


def read(name):
    def unique(pairs):
        result = {}
        for key, value in pairs:
            require(key not in result, name + ": duplicate JSON key " + key)
            result[key] = value
        return result

    def finite_float(token):
        value = float(token)
        require(math.isfinite(value), name + ": nonfinite JSON number")
        return value

    def reject_constant(token):
        raise SystemExit(name + ": nonfinite JSON constant " + token)

    return json.loads(regular_path(ROOT / name).read_bytes(), object_pairs_hook=unique,
                      parse_float=finite_float, parse_constant=reject_constant)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def exact_int(value, expected):
    require(type(value) is int, "receipt field must be an integer")
    return value == expected


def exact_inventory(entries, key, expected, label):
    require(isinstance(entries, list), label + ": expected list")
    names = [entry[key] for entry in entries]
    require(len(names) == len(expected) and set(names) == set(expected),
            label + ": missing, duplicate or unexpected entry")


manifest = read("MANIFEST.json")
require(isinstance(manifest, dict) and set(manifest) == {"schema", "files"},
        "manifest inventory fields: unexpected or missing field")
require(manifest["schema"] == "p1-initramfs-expansion-export-v1", "wrong evidence schema")
exact_inventory(manifest["files"], "path", (
    "raw/v1/qualification.json",
    "raw/v1/controls.stdout",
    "raw/v1/controls.stderr",
    "raw/v1/stock-expand.stdout",
    "raw/v1/stock-expand.stderr",
    "raw/v1/stock-output-01/manifest.json",
    "raw/v1/independent-gzip.json",
    "raw/v1/tools/linux/prepare_stock_initramfs.py",
    "raw/v2/qualification.json",
    "raw/v2/controls.stdout",
    "raw/v2/controls.stderr",
    "raw/v2/stock-expand.stdout",
    "raw/v2/stock-expand.stderr",
    "raw/v2/stock-output-01/manifest.json",
    "raw/v2/source-pins.json",
    "independent/fifo-negative.json",
    "independent/fifo-corrected.json",
    "independent/REVIEW.md",
    "independent/review.json",
), "sealed files")
for entry in manifest["files"]:
    require(isinstance(entry, dict) and set(entry) == {"path", "bytes", "sha256"},
            "sealed file inventory fields: unexpected or missing field")
    path = regular_path(ROOT / entry["path"])
    require(path.resolve().is_relative_to(ROOT), "evidence check: path.resolve().is_relative_to(ROOT)")
    require(exact_int(entry["bytes"], path.stat().st_size), "evidence check: path.stat().st_size == entry[\"bytes\"]")
    require(digest(path) == entry["sha256"], "artifact digest: " + entry["path"])

# The historical raw and independent subtrees are closed inventories.
# Do not silently bless unsealed receipts alongside the 19 pinned files.
sealed_paths = {Path(row["path"]) for row in manifest["files"]}
sealed_dirs = {parent for path in sealed_paths for parent in path.parents}
for subtree in ("raw", "independent"):
    pending = [ROOT / subtree]
    while pending:
        directory = pending.pop()
        for child in directory.iterdir():
            relative = child.relative_to(ROOT)
            require(not child.is_symlink(), "unsealed evidence entry: " + str(relative))
            if child.is_dir():
                require(relative in sealed_dirs, "unsealed evidence entry: " + str(relative))
                pending.append(child)
            else:
                require(relative in sealed_paths and child.is_file(),
                        "unsealed evidence entry: " + str(relative))

outputs = []
previous_expansion_end = None
for version, count in ((1, 7), (2, 8)):
    prefix = f"raw/v{version}"
    commands = read(prefix + "/qualification.json")
    exact_inventory(commands, "name", ("controls", "stock-expand"), prefix + " commands")
    # These are historical, fixed command receipts, not a general argv parser.
    work = ("/srv/mirbi/memory/projects/p1-proshka-20261218/"
            f"initramfs-expansion-0{version}")
    control_script = ("test_stock_initramfs_preparation.py" if version == 1
                      else "test_stock_initramfs.py")
    expected_argv = {
        "controls": ["python3", f"{work}/tests/{control_script}"],
        "stock-expand": [
            "python3", f"{work}/tools/linux/prepare_stock_initramfs.py",
            "/srv/mirbi/memory/projects/p1-a6a743/stock-desktop-hosted-01/inputs/"
            "initrd.img-6.8.0-151-generic", "--source-sha256",
            "6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863",
            "--output-dir", f"{work}/stock-output-01",
        ],
    }
    timing = {}
    for command in commands:
        require(isinstance(command, dict) and set(command) == {
            "name", "argv", "started_utc", "seconds", "returncode",
            "stdout_bytes", "stdout_sha256", "stderr_bytes", "stderr_sha256",
        }, prefix + ": receipt scope: command fields")
        seconds = command.get("seconds")
        require(type(seconds) in (int, float) and 0 < seconds <= 86400,
                prefix + ": command timing: invalid duration")
        try:
            started = datetime.fromisoformat(command.get("started_utc"))
        except (ValueError, TypeError):
            raise SystemExit(prefix + ": command timing: invalid start timestamp")
        require(started.utcoffset() == timedelta(0) and
                started.date().isoformat() == "2026-12-18",
                prefix + ": command timing: expected historical UTC date")
        timing[command["name"]] = (started, seconds)
        require(command["argv"] == expected_argv[command["name"]],
                prefix + ": command identity mismatch: " + command["name"])
        require(exact_int(command["returncode"], 0), "evidence check: command[\"returncode\"] == 0")
        for stream in ("stdout", "stderr"):
            path = ROOT / prefix / (command["name"] + "." + stream)
            require(exact_int(command[stream + "_bytes"], path.stat().st_size), "evidence check: path.stat().st_size == command[stream + \"_bytes\"]")
            require(digest(path) == command[stream + "_sha256"], "evidence check: digest(path) == command[stream + \"_sha256\"]")
    # The historical controls emitted only a unittest stderr report, while
    # successful expansion emitted only its stdout receipt. A resealed warning
    # or error in either previously empty stream contradicts that record.
    for stream in ("controls.stdout", "stock-expand.stderr"):
        require((ROOT / prefix / stream).stat().st_size == 0,
                prefix + ": unexpected diagnostic stream: " + stream)
    # The commands ran sequentially; allow 1 ms for wall/monotonic clock
    # measurement differences. This is consistency, not proof of execution.
    control_start, control_duration = timing["controls"]
    expand_start, expand_duration = timing["stock-expand"]
    require((expand_start - control_start).total_seconds() + 0.001 >= control_duration,
            prefix + ": command timing: expansion starts before controls finish")
    if previous_expansion_end is not None:
        require((control_start - previous_expansion_end).total_seconds() + 0.001 >= 0,
                prefix + ": version chronology: corrected run precedes original completion")
    previous_expansion_end = expand_start + timedelta(seconds=expand_duration)
    controls = (ROOT / prefix / "controls.stderr").read_text().splitlines()
    expected_tests = [
        "test_bad_gzip_crc_length_truncation_and_trailing_data",
        "test_concatenated_gzip_and_trailer_boundaries",
        "test_cpio_metadata_and_extent_validation",
        "test_exact_cap_and_decompression_bomb_bound",
        "test_exact_single_and_mixed_archives",
        "test_immutable_source_and_exclusive_output",
        "test_padding_is_added_only_between_archive_spans",
    ]
    if version == 2:
        expected_tests.insert(5, "test_fifo_refused_without_waiting_for_a_writer")
    expected_rows = [f"{name} (__main__.ExpansionTests.{name}) ... ok"
                     for name in expected_tests]
    require(controls[:count] == expected_rows and len(controls) == count + 5
            and controls[count:count + 2] == ["", "-" * 70]
            and re.fullmatch(rf"Ran {count} tests in [0-9]+[.][0-9]+s",
                             controls[count + 2]) is not None
            and controls[count + 3:] == ["", "OK"],
            prefix + ": control test report does not match expected passing tests")
    # unittest reports rounded seconds; the enclosing subprocess wall time
    # must include that interval (allow 1 ms for display rounding).
    reported_seconds = float(controls[count + 2].split()[-1][:-1])
    require(reported_seconds <= control_duration + 0.001,
            prefix + ": control duration shorter than test report")
    output = read(prefix + "/stock-output-01/manifest.json")
    require(isinstance(output, dict) and set(output) == {
        "schema", "input_bytes", "input_sha256", "output_bytes", "output_sha256",
        "max_output_bytes", "zlib_runtime", "gzip_members",
        "inserted_inter_archive_zero_bytes", "cpio_archives", "archive_sequence_sha256",
        "members", "all_cpio_archive_bytes_and_order_preserved",
        "guest_files_extracted_or_repacked", "physical_execution",
        "requires_new_memory_admission", "source_path", "source_identity",
        "source_unchanged_two_hash_passes", "output_filename", "saved_output_verified",
    } and output["zlib_runtime"] == "1.3.1", prefix + ": receipt scope: output fields or zlib runtime")
    require(output["source_unchanged_two_hash_passes"] is True and output["saved_output_verified"] is True, "evidence check: output[\"source_unchanged_two_hash_passes\"] and output[\"saved_output_verified\"]")
    require(output["all_cpio_archive_bytes_and_order_preserved"] is True, "evidence check: output[\"all_cpio_archive_bytes_and_order_preserved\"]")
    require(exact_int(output["input_bytes"], 19657493) and exact_int(output["output_bytes"], 38792704), "evidence check: output[\"input_bytes\"] == 19657493 and output[\"output_bytes\"] == 38792704")
    require(output["input_sha256"] == "6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863", "evidence check: output[\"input_sha256\"] == \"6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863\"")
    require(output["output_sha256"] == "fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874", "evidence check: output[\"output_sha256\"] == \"fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874\"")
    require(exact_int(output["inserted_inter_archive_zero_bytes"], 0) and exact_int(output["gzip_members"], 1), "evidence check: output[\"inserted_inter_archive_zero_bytes\"] == 0 and output[\"gzip_members\"] == 1")
    require(output["physical_execution"] is False and output["guest_files_extracted_or_repacked"] is False, "evidence check: not output[\"physical_execution\"] and not output[\"guest_files_extracted_or_repacked\"]")
    require(output["requires_new_memory_admission"] is True, "evidence check: output[\"requires_new_memory_admission\"]")
    require(output["schema"] == "p1-stock-initramfs-expansion-v1", "wrong output receipt schema")
    # Bind the saved output to the historical invocation and its source stat
    # receipt. These are fixed observations, not fresh filesystem attestation.
    require(type(output["max_output_bytes"]) is int
            and output["max_output_bytes"] == 134217728
            and output["source_path"] == expected_argv["stock-expand"][2]
            and output["output_filename"] == "initrd.expanded.cpio",
            prefix + ": output provenance mismatch")
    expected_identity = {
        "st_dev": 2048, "st_ino": 10297456, "st_mode": 33152,
        "st_size": 19657493, "st_mtime_ns": 1797582485058908373,
        "st_ctime_ns": 1797582485726907900,
    }
    identity = output["source_identity"]
    require(isinstance(identity, dict) and identity.keys() == expected_identity.keys()
            and all(type(identity[key]) is int and identity[key] == value
                    for key, value in expected_identity.items()),
            prefix + ": output provenance source identity mismatch")
    archives = output["cpio_archives"]
    expected_archives = (
        (11561688, 261, "24d915add059921e30adda2dc02b19e6e70ba4191cce352624a47a7da584dd5b"),
        (27230308, 267, "42190090694fb8d816e596f17f462692f4f13f820630b318038dad915f2fb46f"),
    )
    require(isinstance(archives, list) and len(archives) == len(expected_archives),
            "wrong CPIO archive inventory")
    for archive, (size, entries, sha) in zip(archives, expected_archives):
        require(isinstance(archive, dict) and set(archive) == {
            "bytes", "entries_including_trailer", "sha256",
        }, prefix + ": receipt scope: archive fields")
        require(exact_int(archive["bytes"], size) and
                exact_int(archive["entries_including_trailer"], entries) and
                archive["sha256"] == sha, "wrong CPIO archive identity")
    require(output["archive_sequence_sha256"] ==
            "d4a2dac8841a31c0d9a211b9e9d9dcff9968724cae249238ec4083788a47927b",
            "wrong CPIO archive sequence digest")
    # Historical input has one raw CPIO followed by one gzip member.
    # Validate the member map independently of the archive summary above.
    expected_members = [
        {"kind": "cpio", "source_offset": 0, "source_bytes": 11561688,
         "output_offset": 0, "output_bytes": 11561688},
        {"kind": "gzip", "source_offset": 11561984, "source_bytes": 8095509,
         "source_sha256": "9dbc3b58ea5d54acde964bf2c6281210c9c230cace0496fc7c3bcd68c288905f",
         "output_offset": 11561984, "output_bytes": 27230720,
         "decoded_sha256": "043ec66b08d33ee9db3117829e119e5d1677da52b764b2ea3688775f4dd3baf2",
         "archives": 1},
    ]
    members = output["members"]
    require(isinstance(members, list) and len(members) == len(expected_members),
            prefix + ": wrong member map inventory")
    for member, expected in zip(members, expected_members):
        require(isinstance(member, dict) and member.keys() == expected.keys(),
                prefix + ": wrong member map fields")
        for name, value in expected.items():
            require(type(member[name]) is type(value) and member[name] == value,
                    prefix + ": wrong member map field: " + name)
    stdout = read(prefix + "/stock-expand.stdout")
    require(isinstance(stdout, dict) and set(stdout) == {
        "input_sha256", "output_sha256", "input_bytes", "output_bytes",
        "gzip_members", "saved_output_verified"
    }, "stdout receipt inventory mismatch")
    for name, value in stdout.items():
        require(type(value) is type(output[name]) and value == output[name],
                "stdout receipt contradicts output manifest: " + name)
    outputs.append(output)
require(outputs[0]["cpio_archives"] == outputs[1]["cpio_archives"], "evidence check: outputs[0][\"cpio_archives\"] == outputs[1][\"cpio_archives\"]")

source_pins = read("raw/v2/source-pins.json")
exact_inventory(source_pins, "path",
                ("tools/linux/prepare_stock_initramfs.py", "tests/test_stock_initramfs.py"),
                "qualified source pins")
# Anchor the original qualified sources independently of the resealable
# inventory. A newer source needs a new qualification, not a rewritten pin.
historical_source_pins = {
    "tools/linux/prepare_stock_initramfs.py": (
        12076, "cc83f60162d97ff0361facc62ea48931fca0c09ef95a7d8030b18a909a37eba5"),
    "tests/test_stock_initramfs.py": (
        7436, "28cabfd0fc1df2b3c11f942659aedd54a5a43e9aed61a82d1623abf6029c63a2"),
}
for entry in source_pins:
    require(isinstance(entry, dict) and set(entry) == {"path", "bytes", "sha256"},
            "source pin inventory fields: unexpected or missing field")
    size, sha = historical_source_pins[entry["path"]]
    require(exact_int(entry["bytes"], size) and entry["sha256"] == sha,
            "historical source pin changed: " + entry["path"])
    path = regular_path(REPO / entry["path"])
    require(exact_int(entry["bytes"], path.stat().st_size) and digest(path) == entry["sha256"], "evidence check: path.stat().st_size == entry[\"bytes\"] and digest(path) == entry[\"sha256\"]")

gzip = read("raw/v1/independent-gzip.json")
require(isinstance(gzip, dict) and set(gzip) == {
    "gzip_binary", "gzip_version", "gzip_returncode", "stderr", "gzip_output_bytes",
    "gzip_output_sha256", "prefix_exact", "suffix_exact", "output_sha256", "cpu_count",
}, "gzip receipt scope: unexpected or missing field")
# The historical independent comparison used GNU gzip 1.13 without diagnostics.
# This checks receipt consistency, not the identity of a currently installed tool.
require(gzip["gzip_binary"] == "/usr/bin/gzip" and
        gzip["gzip_version"] == "gzip 1.13" and gzip["stderr"] == "" and
        type(gzip["cpu_count"]) is int and gzip["cpu_count"] == 32,
        "gzip receipt: inconsistent tool or host observations")
require(exact_int(gzip["gzip_returncode"], 0) and gzip["prefix_exact"] is True and gzip["suffix_exact"] is True, "evidence check: gzip[\"gzip_returncode\"] == 0 and gzip[\"prefix_exact\"] and gzip[\"suffix_exact\"]")
require(gzip["output_sha256"] == outputs[1]["output_sha256"], "evidence check: gzip[\"output_sha256\"] == outputs[1][\"output_sha256\"]")
require(exact_int(gzip["gzip_output_bytes"], 27230720), "evidence check: gzip[\"gzip_output_bytes\"] == 27230720")
require(gzip["gzip_output_sha256"] == "043ec66b08d33ee9db3117829e119e5d1677da52b764b2ea3688775f4dd3baf2", "evidence check: gzip[\"gzip_output_sha256\"] == \"043ec66b08d33ee9db3117829e119e5d1677da52b764b2ea3688775f4dd3baf2\"")

# The archived pre-fix source is also a historical pin, not a mutable
# file whose identity can be redefined by resealing the FIFO receipts.
require(digest(ROOT / "raw/v1/tools/linux/prepare_stock_initramfs.py") ==
        "ff634f7b19c44f64fc7d09f0a2f40aaf3ebef91fd42db0a8658fc4438bf2d773",
        "historical original source changed")

bad = read("independent/fifo-negative.json")
fixed = read("independent/fifo-corrected.json")
fifo_fields = {"timed_out", "stdout", "stderr", "source_sha256", "argv",
               "elapsed_seconds", "output_exists"}
require(isinstance(bad, dict) and set(bad) == fifo_fields | {"timeout_seconds"}
        and isinstance(fixed, dict) and set(fixed) == fifo_fields | {"exit_code"},
        "FIFO receipt scope: unexpected or missing field")
require(bad["timed_out"] is True and bad["output_exists"] is False, "evidence check: bad[\"timed_out\"] and not bad[\"output_exists\"]")
require(bad["source_sha256"] == digest(ROOT / "raw/v1/tools/linux/prepare_stock_initramfs.py"), "evidence check: bad[\"source_sha256\"] == digest(ROOT / \"raw/v1/tools/linux/prepare_stock_initramfs.py\")")
require(fixed["timed_out"] is False and exact_int(fixed["exit_code"], 2) and fixed["output_exists"] is False, "evidence check: not fixed[\"timed_out\"] and fixed[\"exit_code\"] == 2 and not fixed[\"output_exists\"]")
require(fixed["source_sha256"] == digest(REPO / "tools/linux/prepare_stock_initramfs.py"), "evidence check: fixed[\"source_sha256\"] == digest(REPO / \"tools/linux/prepare_stock_initramfs.py\")")

# Bind the negative and corrected FIFO controls to their actual invocations,
# refusal message and timing boundaries, rather than trusting resealed booleans.
fifo_root = "/workspace/scratch/36b210e80f6e/initramfs-independent/"
for receipt, suffix, output in ((bad, "ff634", "must-not-exist"),
                                (fixed, "cc83", "must-not-exist-v2")):
    require(receipt["argv"] == [
        "python3", fifo_root + "prepare_stock_initramfs_" + suffix + ".py",
        fifo_root + "input.fifo", "--source-sha256", "0" * 64,
        "--output-dir", fifo_root + output,
    ], "FIFO receipt: wrong command")
    require(receipt["stdout"] == "", "FIFO receipt: unexpected stdout")
    elapsed = receipt["elapsed_seconds"]
    require(type(elapsed) in (int, float) and elapsed >= 0,
            "FIFO receipt: invalid duration")
require(type(bad["timeout_seconds"]) is int and bad["timeout_seconds"] == 1
        and bad["elapsed_seconds"] >= 1 and bad["stderr"] == "",
        "FIFO receipt: invalid negative timeout evidence")
require(fixed["elapsed_seconds"] < 2 and
        fixed["stderr"] == "initramfs preparation refused: input is not a bounded regular file\n",
        "FIFO receipt: invalid corrected refusal evidence")

review = read("independent/review.json")
require(review["schema"] == "p1-independent-stock-initramfs-review-v1",
        "independent review: wrong schema")
require(review["source_before_sha256"] == bad["source_sha256"] and
        review["source_after_sha256"] == fixed["source_sha256"],
        "independent review: wrong source identity")
require(review["result"] == "PASS after FIFO refusal fix",
        "independent review: wrong result or scope")
# This is the fixed historical review scope, not an attestation of a new run.
# A resealed receipt must not silently expand the reviewer or hardware claims.
expected_review_scope = {'reviewer': '/root/skrillex_recovery',
 'reviewed': ['CPIO field extents and four-byte alignment',
              'newc zero checksum and crc-format unsigned byte sum',
              'TRAILER!!! identities/order and hardlink tuple metadata preserved byte-for-byte',
              'bounded gzip output and CRC/ISIZE verification',
              'input expected hash and before/after fd identity/hash checks',
              'exclusive new output directory/files plus saved output hash before manifest',
              'strict subset refuses unsupported compression and trailerless archives'],
 'independent_execution': ['FIFO without writer: old source timed out after 1 second, no output '
                           'created',
                           'same FIFO: corrected source returns2 with regular-file refusal in '
                           'under2s, no output created'],
 'scope_limits': ['Existing author suite not redundantly rerun',
                  'No physical RAM admission or guest execution by this review',
                  'Input/output byte limits do not represent a total host RSS bound'],
 'primary_format_source': 'https://www.kernel.org/doc/html/latest/driver-api/early-userspace/buffer-format.html'}
require(isinstance(review, dict) and review.keys() == (
    expected_review_scope.keys() | {"schema", "source_before_sha256",
                                    "source_after_sha256", "result", "receipts"}),
    "independent review: unexpected or missing field")
# The companion Markdown is a historical record, not arbitrary new evidence.
require(digest(ROOT / "independent/REVIEW.md") ==
        "56f966b98e2a2aabccbb6cedcd6776d94ba4521143bf1956a1c1942e11222a8c",
        "independent review: changed historical Markdown")
for name, expected in expected_review_scope.items():
    require(review.get(name) == expected, "independent review: wrong scope field: " + name)
receipts = review["receipts"]
require(isinstance(receipts, dict) and set(receipts) ==
        {"fifo-negative.json", "fifo-corrected.json"},
        "independent review: wrong receipt inventory")
for name, entry in receipts.items():
    require(isinstance(entry, dict) and set(entry) == {"bytes", "sha256"},
            "independent review receipt scope: unexpected or missing field")
    path = ROOT / "independent" / name
    require(exact_int(entry["bytes"], path.stat().st_size) and
            entry["sha256"] == digest(path),
            "independent review: receipt identity mismatch")

# The semantic checks above explain contradictions; this fixed packet also
# needs a trusted inventory commitment to detect otherwise plausible resealing.
# Sorting permits harmless changes to manifest formatting and row order.
inventory = sorted((row["path"], row["bytes"], row["sha256"])
                   for row in manifest["files"])
inventory_digest = hashlib.sha256(
    json.dumps(inventory, separators=(",", ":")).encode("utf-8")).hexdigest()
require(inventory_digest ==
        "5eae3bc3239f18d41aadd9f0961ff3edd57f02d99f5e27e8312acfa70c2dd3a1",
        "historical artifact inventory changed; new qualification required")

print(json.dumps({"passed": True, "sealed_artifacts": len(manifest["files"]),
                  "current_controls": 8, "fifo_before_after": "verified",
                  "stock_output_bytes": outputs[1]["output_bytes"],
                  "stock_output_sha256": outputs[1]["output_sha256"],
                  "physical_execution": False}, indent=2))
