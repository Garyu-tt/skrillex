#!/usr/bin/env python3
"""Verify historical MMX shift/multiply evidence and optional current source."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath

ROOT = Path(__file__).resolve().parent
REPO = ROOT.parents[2]
BASE = "d23e3cb74a629ce729bf29cd77a2f1601e5f2e44"
COMMIT = "9a09d1d8d16ff7a30b3bb8964fd94b97899795e4"
TREE = "6d539c7d277bd08b5bfc92aa49cf863be9d7441e"
FREEZE_SHA = "c634e3a988f200f7a3df957614e1c349d9f3d61243e2410ca0b6616ed59327ba"
INPUT_SHA = "51164dc6bfb94bdbe010516c02e6d68647bdbf423bf7052eaeb905b9ce211c0f"
CORPUS = "e87570f9a20413dc83383692d58e9d04bcef1dc9f3ec8e71be2a1b49f6d60b11"
ARCHIVE = "0f55bb428c11fc34ec086c9d32e96b3e7ca7e809f610a518aac55367f76714f3"
DRIVER = "3eed2836b21f7ca5002a7222f1124fcf93b500ab078e2aa31938e16b2bc5770e"
QUALIFY = "fe65c80621dee263b83c8acf2cba6887adc930571b490f2f99a4424906e1fe38"
WSL = ("/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/"
       "cab492c50379/p0/p1-mmx-shift-proshka-20261218-v1")


def require(value, message):
    if not value:
        raise ValueError("MMX shift/multiply evidence: " + message)


def unique(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, "duplicate JSON key: " + key)
        result[key] = value
    return result


def safe(name):
    p = PurePosixPath(name)
    require(name and not p.is_absolute() and ".." not in p.parts and
            str(p) == name and "\\" not in name, "unsafe path: " + name)
    return p


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def data(name):
    return json.loads((ROOT / safe(name)).read_bytes(), object_pairs_hook=unique)


def text(name):
    return (ROOT / safe(name)).read_text(encoding="utf-8-sig")


def seals(directory, records, exclusions=()):
    actual = set()
    for path in directory.rglob("*"):
        require(not path.is_symlink() and (path.is_file() or path.is_dir()),
                "nonregular artifact: " + str(path))
        if path.is_file():
            actual.add(path.relative_to(directory).as_posix())
    require(actual == set(records) | set(exclusions), "artifact inventory: " + str(directory))
    for name, record in records.items():
        path = directory / safe(name)
        size = record.get("bytes", record.get("size"))
        require(type(size) is int and path.stat().st_size == size and
                sha(path) == record["sha256"], "artifact seal: " + name)


def commands(directory, names):
    records = data(directory + "/commands.json")
    require(len(records) == len(names) and {r["name"] for r in records} == set(names),
            "command inventory: " + directory)
    for r in records:
        require(type(r["returncode"]) is int and r["returncode"] == 0,
                "command exit: " + r["name"])
        require(isinstance(r["argv"], list) and r["argv"], "command argv: " + r["name"])
        for kind in ("stdout", "stderr"):
            path = ROOT / directory / (r["name"] + "." + kind)
            require(sha(path) == r[kind + "_sha256"], "command stream: " + str(path))
        require(not (ROOT / directory / (r["name"] + ".stderr")).read_bytes(),
                "unexpected stderr: " + r["name"])
    return {r["name"]: r for r in records}


def corpus(name, native):
    expected = []
    if native:
        expected += ["MMX native memory footprint PASS: 308 probes (297 tail, 11 head); full m64 including zero count",
                     "MMX native immediate REX PASS: 128 probes"]
    expected += ["MMX shift/multiply arithmetic corpus cases=1912320 native=%d immediate-native=%d sha256=%s" %
                 (1912320 if native else 0, 557056 if native else 0, CORPUS),
                 "MMX shift/multiply guest reference PASS cases=49042; CPUID unchanged"]
    if not native:
        expected += ["MMX shift/multiply guest native PASS cases=49042; CPUID unchanged"]
    require(text(name).splitlines() == expected, "corpus semantics: " + name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--strict-source", action="store_true")
    args = parser.parse_args()
    manifest = data("evidence-manifest.json")
    require(manifest["schema"] == "p1-mmx-shift-multiply-evidence-v1" and
            manifest["candidate_commit"] == COMMIT, "top manifest identity")
    seals(ROOT, manifest["files"], ["evidence-manifest.json"])

    require(sha(ROOT / "source-freeze.json") == FREEZE_SHA, "fixed reviewed source identity")
    require(sha(ROOT / "transport/arm-input-manifest.json") == INPUT_SHA,
            "fixed complete build input identity")
    freeze = data("source-freeze.json")
    inputs = data("transport/arm-input-manifest.json")
    require(freeze["candidate_commit"] == inputs["candidate_commit"] == COMMIT and
            freeze["candidate_tree"] == inputs["candidate_tree"] == TREE and
            freeze["base_commit"] == inputs["base_commit"] == BASE, "source commits")
    require(len(freeze["files"]) == 20 and len(inputs["files"]) == 124 and
            len(inputs["baseline_files"]) == 122 and
            inputs["review_files"] == freeze["files"] and
            all(inputs["files"].get(n) == h for n, h in freeze["files"].items()),
            "review/build source subset")
    require(freeze["corpus_sha256"] == inputs["corpus_sha256"] == CORPUS and
            freeze["corpus_cases"] == 1912320 and freeze["guest_cases_per_mode"] == 49042 and
            freeze["native_immediate_cases"] == 557056 and
            freeze["native_footprints"] == 308 and
            freeze["native_rex_immediate_controls"] == 128 and
            freeze["physical_execution"] is False, "measured scope")
    require(inputs["files"]["source/x64_cpuid.c"] ==
            inputs["baseline_files"]["source/x64_cpuid.c"], "unchanged CPUID source")
    for kind in ("baseline", "candidate"):
        require(sha(ROOT / ("transport/" + kind + ".patch")) == inputs[kind + "_patch_sha256"],
                "source patch: " + kind)
    if args.strict_source:
        for name, digest in inputs["files"].items():
            path = REPO / safe(name)
            require(path.is_file() and not path.is_symlink() and sha(path) == digest,
                    "current source: " + name)

    enum = data("enum-compatibility.json")
    require(enum["pass"] is True and enum["base_commit"] == BASE and
            [p["preserved_existing_values"] for p in enum["profiles"]] == [60, 141, 144] and
            [p["added"] for p in enum["profiles"]] == [
                {}, {"SKR_X64_SYSTEM_MMX_SHIFT_IMMEDIATE": 141},
                {"SKR_X64_SYSTEM_MMX_SHIFT_IMMEDIATE": 144}], "append-only enum")
    audit = data("contract-audit/source.json")
    require(audit["commit"] == BASE and audit["new_execution"] is False and
            all(inputs["baseline_files"].get(n) == h for n, h in audit["files"].items()),
            "independent contract audit base identity")

    commands("host", ["initial-build2", "initial-default", "initial-matrix", "expanded-build",
                     "expanded-matrix", "combined-default", "combined-matrix", "related-sse",
                     "related-masked-sse", "related-alu", "related-compare",
                     "sanitize-build", "sanitize-run"])
    host = data("host/result.json")
    require(host["pass"] is True and host["candidate_commit"] == COMMIT and
            host["physical_execution"] is False and
            host["sanitizer_environment"] == {
                "ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1",
                "UBSAN_OPTIONS": "halt_on_error=1"}, "host qualification")
    require("unused-function" in text("host/initial-build.stderr") and
            len(host["historical_failures"]) == 1 and
            host["historical_failures"][0]["not_final_source"] is True,
            "retained development failure boundary")
    for name in ("expanded-matrix", "combined-matrix", "sanitize-run"):
        corpus("host/" + name + ".stdout", True)

    independent = data("independent/manifest.json")
    require(len(independent["files"]) == 23, "independent artifact count")
    seals(ROOT / "independent", independent["files"], ["manifest.json"])
    review = data("independent/review.json")
    require(review["reviewer"] == "softfloat_recovery" and review["status"] == "PASS" and
            review["blocking_findings"] == [] and review["source_modified"] is False and
            review["candidate_commit"] == COMMIT and review["candidate_tree"] == TREE and
            review["source_sha256"] == freeze["files"] and
            data("independent/source-freeze.json") == freeze and
            review["corpus_sha256"] == CORPUS and review["physical_execution"] is False,
            "independent source review")
    commands("independent", ["o3-build", "x64-mmx-shift-multiply",
                            "x64-mmx-shift-multiply-default", "x64-mmx-shift-multiply-sse",
                            "symbols", "immediate-assembly", "ordinary-assembly", "rex-assembly"])
    for name in ("x64-mmx-shift-multiply", "x64-mmx-shift-multiply-sse"):
        corpus("independent/" + name + ".stdout", True)
    asm = data("independent/asm-audit.json")
    require({n: r["native_paths"] for n, r in asm.items()} == {
        "immediate-assembly.stdout": 2048, "ordinary-assembly.stdout": 11,
        "rex-assembly.stdout": 128}, "native asm path inventory")
    for record in asm.values():
        require(record["saved_range"] == [32, 544] and
                record["image_range"] == [544, 1056] and record["overlap"] is False,
                "native asm storage lifetime")

    meta = data("transport/transfer-meta.json")
    require(meta["archive_sha256"] == ARCHIVE and meta["archive_bytes"] == 83239 and
            meta["driver_sha256"] == DRIVER and meta["driver_bytes"] == 4017,
            "transport payload identity")
    receipts = data("transport/upload-receipts.json")
    require(receipts["metadata"] == meta and len(receipts["receipts"]) == 61,
            "upload receipt identity")
    for r in receipts["receipts"][:59]:
        require(r["exit_code"] == 0 and not r["stderr"] and int(r["stdout"]) == r["bytes"],
                "upload chunk receipt")
    for r, kind, size in zip(receipts["receipts"][-2:], ["payload", "driver"], [110988, 4017]):
        require(r["assembly"] == kind and r["code"] == 0 and
                int(r["stdout"]) == size and not r["stderr"], "payload assembly receipt")
    require(data("arm/manifest.json") == inputs, "executed input manifest")
    for name, expected in (("driver.py", DRIVER), ("qualify_arm.py", QUALIFY)):
        require(sha(ROOT / "transport" / name) == sha(ROOT / "arm" / name) == expected,
                "executed script identity: " + name)
    donor = {"head": inputs["donor_commit"], "tree": inputs["donor_tree"], "status": ""}
    prepared = data("arm/prepared.json")
    require(prepared["archive_sha256"] == ARCHIVE and prepared["candidate_commit"] == COMMIT and
            prepared["source_sha256"] == inputs["files"] and prepared["donor_before"] == donor and
            prepared["host_machine"] == "x86_64" and
            prepared["host_cpu"]["vendor_id"] == "GenuineIntel", "prepared source identity")
    driver = data("arm/driver-result.json")
    require(driver["schema"] == "mmx-shift-multiply-wsl-driver-v1" and
            type(driver["exit_code"]) is int and driver["exit_code"] == 0 and
            driver["donor_before"] == driver["donor_after"] == donor and
            driver["physical_execution"] is False and
            driver["argv"] == ["/usr/bin/python3", "-B", WSL + "/qualify_arm.py",
                               WSL + "/source", WSL + "/baseline", WSL + "/qualification-01"],
            "driver outcome and donor preservation")
    require(data("arm/driver.stdout") == driver and not text("arm/driver.stderr") and
            not text("arm/validation.stderr") and
            text("arm/validation.stdout") == "ARM MMX SHIFT/MULTIPLY QUALIFICATION PASS 19\n",
            "driver result streams")
    intent = data("transport/launch-intent.json")
    require(intent == data("arm/launch-intent.json") and intent["candidate_commit"] == COMMIT and
            intent["archive_sha256"] == ARCHIVE and intent["driver_sha256"] == DRIVER and
            intent["command"] == "wsl.exe -d Ubuntu -- python3 -B " + WSL + "/driver.py" and
            intent["physical_execution"] is False, "launch intent")
    raw = data("transport/launch-tool-receipt.json")
    require(raw["isError"] is False, "launch transport")
    response = json.loads(raw["content"][0]["text"], object_pairs_hook=unique)
    require(response["code"] == 0 and not response["stderr"], "launch command")
    launch = json.loads(response["stdout"], object_pairs_hook=unique)
    require(launch == data("arm/launch.json") and launch["ProcessId"] == 11920 and
            launch["ReturnValue"] == 0, "single recorded WMI launch")
    exported = data("transport/export-inventory.json")
    require(exported["bytes"] == 16488 and exported["sha256"] ==
            "d4cde8df4a4df3c69755bf0d9b732fecbbdec3d9a38b5a5831ef587678893cc1" and
            len(exported["files"]) == 51, "remote export identity")
    seals(ROOT / "arm", exported["files"])

    targets = ["x64-mmx-shift-multiply", "x64-mmx-shift-multiply-default",
               "x64-mmx-shift-multiply-sse", "x64-system-sse-move",
               "x64-sse-softfloat", "x64-mmx-alu", "x64-mmx-compare-pack"]
    names = ["host-compiler-version", "arm-compiler-version", "arm-cxx-version", "qemu-version",
             "vendor-verification", "build-native-oracle", "run-native-oracle", "build-arm-targets"]
    names += ["run-" + target for target in targets]
    names += ["object-" + profile + "-" + file for file in ("x64_run.c", "x64_lift.c")
              for profile in ("baseline", "candidate")]
    q = "arm/qualification-01"
    arm_commands = commands(q, names)
    for target in targets:
        require(arm_commands["run-" + target]["argv"][:3] ==
                ["/usr/bin/qemu-aarch64", "-cpu", "cortex-a57"], "Cortex-A57 execution profile")
    result = data(q + "/result.json")
    require(result["pass"] is True and result["commands"] == 19 and
            result["qemu_cpu"] == "cortex-a57" and result["physical_execution"] is False and
            result["default_objects"] == [
                {"file": "x64_run.c", "bytes": 37296,
                 "sha256": "b5a4606354525b8ac5a2e58c966cb88e13f2af47295f5e75c76da906a0720f39"},
                {"file": "x64_lift.c", "bytes": 74416,
                 "sha256": "1ee25fadca1e8adde60a3bbe0536ff8facf55254eb7d311179e83e1ddad72e52"}],
            "ARM outcome and default object identity")
    corpus(q + "/run-native-oracle.stdout", True)
    for target in ("x64-mmx-shift-multiply", "x64-mmx-shift-multiply-sse"):
        corpus(q + "/run-" + target + ".stdout", False)
    require("PASS (native AArch64)" in text(q + "/run-x64-system-sse-move.stdout"),
            "related SSE native execution")
    require("guest native PASS cases=19944" in text(q + "/run-x64-mmx-alu.stdout") and
            "guest native PASS cases=16890" in text(q + "/run-x64-mmx-compare-pack.stdout"),
            "previous MMX native execution")
    sse = [json.loads(line, object_pairs_hook=unique)
           for line in text(q + "/run-x64-sse-softfloat.stdout").splitlines()]
    require(sse == [{"mode": mode, "matrix_cases": 20480, "total_cases": 32513,
                     "corpus_sha256": "7f2c6d44b4a39dfc422668fd6d3a5034223ffd7cce45df6cc8c84fb220b2230e",
                     "status": "PASS"} for mode in ("reference", "native")],
            "related masked SSE corpus")
    print("MMX SHIFT/MULTIPLY EVIDENCE PASS: %d sealed artifacts; 124 inputs; %s" %
          (len(manifest["files"]), "current source matches freeze" if args.strict_source
           else "historical source qualification"))


if __name__ == "__main__":
    main()
