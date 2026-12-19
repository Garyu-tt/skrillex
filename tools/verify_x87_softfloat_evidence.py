#!/usr/bin/env python3
"""Verify historical ext80 qualification; optionally bind today's source tree."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import subprocess
import sys

COMMIT = "05d1562cb052a3b69899bf9264a35e9957112251"
TREE = "f0a2c6b472bae1d65d70511482a41974af159e9a"
PIN = "0fa85971024ed751d9660a3c9fdc56df07e6984b"
FREEZE_SHA = "e7514c739d850e9edf778ce91b2aac941f51cbeb5506f021ccdbdb8bc62c8215"
CORPUS = "e18682f241b2e36c642366bdccbba9f3462fb6f43087c43f4ccdf31067db3b6b"
INTEGRATED_MAKE = "abd1045cd35c33aae30abc0225c11285d0c13169e806bf16b10f9985bea89755"
PAYLOAD = "0d5c56e118b4394959dbb7b41672b8b5422072aaa597000287640b4f5a946c30"
DRIVER = "283fd6ba86705b32a42ee572524894acce01a7e2b4f8dfe056ae5994e779148e"
REPOSITORY = Path(__file__).resolve().parents[1]
EVIDENCE = REPOSITORY / "docs/evidence/p1-x87-softfloat-20261218"


def require(condition, detail):
    if not condition:
        raise ValueError(f"ext80 evidence: {detail}")


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, f"duplicate JSON key {key}")
        result[key] = value
    return result


def data(path):
    return json.loads(path.read_bytes(), object_pairs_hook=unique_object)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def safe_name(name):
    relative = PurePosixPath(name)
    require(name and not relative.is_absolute() and ".." not in relative.parts
            and str(relative) == name and "\\" not in name, f"unsafe path {name}")


def inventory(directory):
    found = set()
    for path in directory.rglob("*"):
        require(not path.is_symlink(), f"symlink {path}")
        require(path.is_file() or path.is_dir(), f"special file {path}")
        if path.is_file():
            found.add(path.relative_to(directory).as_posix())
    return found


def seals(directory, records, inventory_exclusions=()):
    require(isinstance(records, dict) and records, f"empty seals {directory}")
    for name, record in records.items():
        safe_name(name)
        path = directory / name
        require(path.is_file() and not path.is_symlink(), f"missing artifact {name}")
        size = record.get("bytes", record.get("size"))
        require(type(size) is int and path.stat().st_size == size, f"artifact size {name}")
        require(sha(path) == record["sha256"], f"artifact digest {name}")
    require(inventory(directory) == set(records) | set(inventory_exclusions),
            f"complete artifact inventory {directory}")


def objects(path):
    return [json.loads(line, object_pairs_hook=unique_object)
            for line in path.read_text().splitlines() if line.startswith("{")]


def corpus(path, native_modes):
    runs = [x for x in objects(path) if "corpus_sha256" in x]
    require(len(runs) == len(native_modes), f"corpus run count {path}")
    # Parallel make goals may finish in either order; require the full multiset.
    for record, native in zip(sorted(runs, key=lambda x: x["native_oracle"]), sorted(native_modes)):
        expected = dict(arithmetic=366624, compare=122208, from_bits=253440,
                        to_bits=253440, pc_rc_controls=12, mask_combinations=64,
                        concurrent_calls=200000, native_oracle=native,
                        corpus_sha256=CORPUS, status="PASS")
        require(record == expected and all(type(record[k]) is type(v) for k, v in expected.items()),
                f"typed corpus result {path}")


def commands(directory, names, independent=False):
    records = data(directory / "commands.json")
    require(len(records) == len(names) and {r["name"] for r in records} == set(names),
            f"command inventory {directory}")
    result = {}
    for record in records:
        name = record["name"]
        expected = 1 if name == "wrong-corpus" else 0
        code = record["returncode"] if independent else record["exit_code"]
        require(type(code) is int and code == expected, f"command exit {name}")
        if not independent:
            require(type(record["expected_exit"]) is int and record["expected_exit"] == expected,
                    f"expected exit {name}")
        require(isinstance(record["argv"], list) and record["argv"]
                and all(type(arg) is str and chr(0) not in arg for arg in record["argv"])
                and bool(record["argv"][0]), f"argv {name}")
        for stream in ("stdout", "stderr"):
            require(sha(directory / f"{name}.{stream}") == record[f"{stream}_sha256"],
                    f"command stream {name}.{stream}")
        if name != "wrong-corpus":
            require((directory / f"{name}.stderr").stat().st_size == 0, f"command stderr {name}")
        else:
            require(record["argv"][-1] == "--expect=" + "0" * 64, "negative corpus argument")
            require((directory / "wrong-corpus.stderr").read_text() ==
                    f"corpus hash mismatch: got {CORPUS} expected {'0' * 64}\n", "negative corpus result")
        result[name] = record
    return result


def vectors(path, vendor):
    records = objects(path)
    require(records[0]["cpu_vendor"] == vendor and len(records) == 385, f"native vectors {path}")
    labels = {"exact_tiny", "inexact_tiny", "denormal_underflow", "denormal_overflow",
              "overflow_inexact", "inexact", "quiet_signaling_nan", "signaling_nan_denormal",
              "unsupported_signaling_nan", "store_overflow", "store_underflow", "store_inexact_integer"}
    controls = {f"{0x340 | (rc << 10) | mask:04x}"
                for rc in range(4) for mask in (0x3f, 0x3d, 0x37, 0x2f, 0x27, 0x1f, 7, 0)}
    require({(x["vector"], x["cw"]) for x in records[1:]} ==
            {(label, control) for label in labels for control in controls}, f"vector coverage {path}")
    for record in records[1:]:
        require(0 <= record["raw_flags"] <= 63 and record["raw_c1"] in (0, 1), "vector flags")
        for field in ("a", "b", "raw_value", "native_value"):
            require(re.fullmatch(r"[0-9a-f]{4}:[0-9a-f]{16}", record[field]), f"vector {field}")


def qualification(directory, mode, freeze):
    host = mode == "host"
    names = ["platform", "gcc", "gxx", "vendor-python-O", "native-oracle", "old-foundation-oracle",
             "native-vectors", "wrong-corpus", "archive-members", "closure-link", "closure-undefined",
             "closure-symbols", "closure-sections", "closure-size", "closure-disassembly"]
    names += ["sanitized-oracle"] if host else ["arm-gcc", "arm-gxx", "qemu", "arm-corpus", "old-foundation-arm"]
    runs = commands(directory, names)
    require(data(directory / "source-freeze.json") == freeze, f"qualification source {mode}")
    expected = dict(schema="x87-softfloat-qualification-v1", mode=mode, status="PASS",
                    candidate_commit=COMMIT, candidate_tree=TREE, source_count=90,
                    commands=len(names), archive_members=61, closure_text=23943 if host else 21308,
                    closure_data=0, closure_bss=0, undefined_symbols=0, tls_or_constructors=False,
                    floating_arithmetic_instructions=[], corpus_sha256=CORPUS, physical_execution=False)
    require(data(directory / "result.json") == expected, f"qualification result {mode}")
    require(runs["native-oracle"]["argv"][-1] == "check-x87-softfloat-oracle", "native oracle target")
    corpus(directory / "native-oracle.stdout", [True])
    vendor = "AuthenticAMD" if host else "GenuineIntel"
    require(objects(directory / "native-oracle.stdout")[0]["cpu_vendor"] == vendor, "native vendor")
    vectors(directory / "native-vectors.stdout", vendor)
    corpus(directory / ("sanitized-oracle.stdout" if host else "arm-corpus.stdout"), [host])
    if host:
        require(runs["sanitized-oracle"]["environment"] == {"ASAN_OPTIONS": "detect_leaks=0"}, "ASan configuration")
        require(any("-fsanitize=address,undefined" in x for x in runs["sanitized-oracle"]["argv"]), "ASan/UBSan command")
    else:
        require(runs["arm-corpus"]["argv"][-1] == "check-x87-softfloat-aarch64", "ARM target")
    for name in ["old-foundation-oracle"] + ([] if host else ["old-foundation-arm"]):
        output = (directory / (name + ".stdout")).read_text()
        require("207360" in output and "e0d03f336e360e4e546ca67ae5bb5767eca6d6bbe517308328de3e0d415f5c3f" in output,
                "shared f32/f64 compatibility")
    members = (directory / "archive-members.stdout").read_text().splitlines()
    require(len(members) == len(set(members)) == 61, "archive membership")
    require((directory / "closure-undefined.stdout").stat().st_size == 0, "undefined symbols")
    size = (directory / "closure-size.stdout").read_text().splitlines()[-1].split()
    require([int(x) for x in size[:3]] == [expected["closure_text"], 0, 0], "closure size")
    sections = (directory / "closure-sections.stdout").read_text()
    require(not any(x in sections for x in (".tdata", ".tbss", ".init_array", ".ctors", ".eh_frame")), "closure storage/runtime")
    require(not re.search(r"\t(?:fadd|fsub|fmul|fdiv|fsqrt|fcmp|fcmpe|fcvt\w*|[su]cvtf|frint\w*|"
                          r"(?:add|sub|mul|div|sqrt)(?:ss|sd|ps|pd))\s",
                          (directory / "closure-disassembly.stdout").read_text()), "host floating arithmetic")


def tool_receipt(record):
    require(record.get("isError") is False, "transport isError")
    decoded = json.loads(record["content"][0]["text"], object_pairs_hook=unique_object)
    require(type(decoded["code"]) is int and decoded["code"] == 0, "transport command status")
    return json.loads(decoded["stdout"], object_pairs_hook=unique_object)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--strict-source", action="store_true", help="also require the integrated 90 source hashes in this checkout")
    args = parser.parse_args()
    manifest = data(EVIDENCE / "manifest.json")
    require(manifest["schema"] == "x87-softfloat-evidence-v1", "manifest schema")
    seals(EVIDENCE, manifest["files"], ["manifest.json"])
    require(sha(EVIDENCE / "source-freeze.json") == FREEZE_SHA, "original source identity")
    freeze = data(EVIDENCE / "source-freeze.json")
    require(freeze["candidate_commit"] == COMMIT and freeze["candidate_tree"] == TREE and
            freeze["upstream_commit"] == PIN and len(freeze["files"]) == 90, "source freeze")
    for name, digest in freeze["files"].items():
        safe_name(name)
        require(re.fullmatch(r"[0-9a-f]{64}", digest), f"source digest {name}")
    qualification(EVIDENCE / "host", "host", freeze)
    qualification(EVIDENCE / "arm/qualification-01", "arm", freeze)

    independent = EVIDENCE / "independent"
    seals(independent, data(independent / "evidence-manifest.json")["files"], ["evidence-manifest.json"])
    review = data(independent / "result.json")
    require(review["schema"] == "independent-x87-softfloat-review-v1" and review["reviewer"] == "mmx_fx_recovery"
            and review["status"] == "PASS" and review["findings"] == [], "independent conclusion")
    require(review["reviewed_commit"] == COMMIT and review["reviewed_tree"] == TREE, "independent candidate")
    before = data(independent / "source-before.json")
    require(len(before) == 82 and before == data(independent / "source-after.json") ==
            review["source_before"] == review["source_after"], "independent source preservation")
    require(all(freeze["files"].get(name) == digest for name, digest in before.items()), "independent source subset")
    for key, expected in dict(commands=6, native_cases=995712, concurrent_calls_per_run=200000,
                             independent_control_word_cases=262144, reserved_precision_output_preservation_cases=65536,
                             extreme_invalid_enum_cases=15, native_vectors=384, inspected_native_instruction_paths=36,
                             remote_upstream_blobs_verified=28, corpus_sha256=CORPUS, physical_execution=False).items():
        require(review[key] == expected, f"independent {key}")
    commands(independent, ["o3-check", "disassembly", "vectors", "compile-abi", "abi-controls", "vendor-python-O"], True)
    corpus(independent / "o3-check.stdout", [True, False])
    vectors(independent / "vectors.stdout", "AuthenticAMD")
    require((independent / "abi-controls.stdout").read_text() ==
            "Independent ext80 ABI PASS: 262144 control-word cases; 65536 reserved-PC output-preservation cases; 15 extreme invalid-enum cases\n", "ABI controls")
    audit = data(independent / "disassembly-audit.json")
    require(audit["pass"] is True and len(audit["functions"]) == 2, "asm audit")
    for function in audit["functions"]:
        require(function["instruction_paths"] == 18 and function["memory_span"] == [8, 16] and
                function["saved_span"] == [16, 528] and function["input_span"] == [528, 1040] and
                function["output_span"] == [1040, 1552], "disjoint asm operands")
    vendor = REPOSITORY / "third_party/bochs-softfloat3e/ext80-manifest.json"
    require(sha(vendor) == freeze["files"][vendor.relative_to(REPOSITORY).as_posix()], "vendor manifest identity")
    upstream = data(independent / "upstream-check.json")
    require(upstream["pass"] is True and upstream["commit"] == PIN and len(upstream["files"]) == 28, "independent upstream pin")
    vendor_files = {r["path"]: r for r in data(vendor)["files"]}
    require({r["path"] for r in upstream["files"]} == set(vendor_files), "upstream inventory")
    for record in upstream["files"]:
        require(record["match"] is True and record["github_git_blob"] == record["expected_git_blob"] ==
                vendor_files[record["path"]]["git_blob"], "upstream blob identity")

    transfer = data(EVIDENCE / "transfer/transfer-manifest.json")
    require(transfer["candidate_commit"] == COMMIT and transfer["candidate_tree"] == TREE and
            transfer["payload_sha256"] == PAYLOAD and transfer["driver_sha256"] == DRIVER and
            transfer["source_freeze_sha256"] == FREEZE_SHA and transfer["source_files"] == 90, "transfer identity")
    arm = EVIDENCE / "arm"
    require(sha(EVIDENCE / "qualify.py") == "d165baea5f231a4a9c516e90e3106a56fee0c43cd915396fd868ec57ee0a622c", "qualification script identity")
    require(sha(arm / "driver.py") == DRIVER and sha(arm / "qualify.py") == sha(EVIDENCE / "qualify.py")
            and sha(arm / "source-freeze.json") == FREEZE_SHA, "executed driver/source identity")
    prepared = data(arm / "prepared.json")
    require(prepared == dict(archive_sha256=PAYLOAD, candidate_commit=COMMIT, candidate_tree=TREE,
                             source_sha256=freeze["files"], donor_used=False, physical_execution=False), "ARM extraction identity")
    driver = data(arm / "driver-result.json")
    require(driver["candidate_commit"] == COMMIT and driver["archive_sha256"] == PAYLOAD and
            driver["exit_code"] == 0 and driver["donor_used"] is False and driver["physical_execution"] is False, "driver outcome")
    require(objects(arm / "driver.stdout") == [driver] and (arm / "driver.stderr").stat().st_size == 0
            and (arm / "validation.stderr").stat().st_size == 0, "driver streams")
    require(objects(arm / "validation.stdout") == [data(arm / "qualification-01/result.json")], "qualification driver linkage")
    readback = tool_receipt(data(EVIDENCE / "transfer/remote-hash-readback.json"))
    require(readback["payload_sha256"] == PAYLOAD and readback["driver_sha256"] == DRIVER, "remote payload readback")
    launch = tool_receipt(data(EVIDENCE / "transfer/launch-receipt.json"))
    require(launch == data(arm / "wmi-launch.json") and launch["return_value"] == 0 and launch["process_id"] == 19784, "launch identity")
    require(data(arm / "wmi-launch-intent.json")["command"] ==
            "wsl.exe -d Ubuntu -- python3 -B " + transfer["wsl_dir"] + "/driver.py", "launch command")
    exported = data(EVIDENCE / "transfer/export-inventory.json")
    require(exported["sha256"] == "45d619f4933a4703dda64998836904ae4b5fa120611319b133971534582b98c4"
            and exported["bytes"] == 80713 and len(exported["files"]) == 54, "remote export identity")
    seals(arm, exported["files"])

    integrated = data(EVIDENCE / "integration/source-freeze.json")
    require(integrated["original_commit"] == COMMIT and integrated["original_tree"] == TREE and
            integrated["base_local_commit"] == "6519e6ee9bf1d41a45c1ee4e04c788b40985a167" and
            integrated["base_remote_commit"] == "c4f4d7566c75efe04e89d223d6d6e4b00e42f142" and
            integrated["base_tree"] == "ca391d47801a239f6c24eec607ce8d275717ef01" and
            integrated["candidate_commit"] == "b563e4077696517f3003fadad7e1a8bfab4d7602" and
            integrated["candidate_tree"] == "1a05aecc56c4e727c8d7e19da9265a1d1dba68a0", "integration identity")
    expected_files = dict(freeze["files"], Makefile=INTEGRATED_MAKE)
    require(integrated["files"] == expected_files and integrated["changed_qualified_inputs"] ==
            {"Makefile": {"original": freeze["files"]["Makefile"], "integrated": INTEGRATED_MAKE}}, "integration source delta")
    remote = data(EVIDENCE / "integration/remote-base-readback.json")
    require(remote["request_url"] == "https://api.github.com/repos/Garyu-tt/skrillex/git/commits/" +
            integrated["base_remote_commit"] and remote["response"]["sha"] == integrated["base_remote_commit"]
            and remote["response"]["tree"]["sha"] == integrated["base_tree"], "remote base readback")
    require(data(EVIDENCE / "integration/local-git-identities.json")["trees"] ==
            {COMMIT: TREE, integrated["base_local_commit"]: integrated["base_tree"],
             integrated["candidate_commit"]: integrated["candidate_tree"]}, "local/remote tree identity bridge")
    require(sha(EVIDENCE / "integration/original-Makefile.txt") == freeze["files"]["Makefile"] and
            sha(EVIDENCE / "integration/qualified-Makefile.txt") == INTEGRATED_MAKE, "Makefile evidence")
    commands(EVIDENCE / "integration", ["native-oracle"])
    corpus(EVIDENCE / "integration/native-oracle.stdout", [True])
    if args.strict_source:
        for name, digest in expected_files.items():
            require(sha(REPOSITORY / name) == digest, f"current source {name}")
    for name in ("tools/verify_x87_softfloat_vendor.py", "tools/verify_softfloat_vendor.py",
                 "third_party/bochs-softfloat3e/manifest.json"):
        require(sha(REPOSITORY / name) == freeze["files"][name], f"vendor verifier/source identity {name}")
    subprocess.run([sys.executable, "-B", str(REPOSITORY / "tools/verify_x87_softfloat_vendor.py")], check=True)
    print(f"Ext80 evidence PASS: {len(manifest['files'])} sealed artifacts; 90 source identities; "
          "AMD + Intel 995712 comparisons; AArch64 corpus; independent review; source="
          + ("integrated checkout" if args.strict_source else "historical freezes"))


if __name__ == "__main__":
    main()
