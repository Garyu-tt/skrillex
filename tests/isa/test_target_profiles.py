#!/usr/bin/env python3
"""Negative and positive tests for target CPU profile validation."""
import copy
import importlib.util
import json
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("validate_target_profiles", ROOT / "tools/isa/validate_target_profiles.py")
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)
BASE = json.loads((ROOT / "isa/targets/tegra-x1-cortex-a57.json").read_text(encoding="utf-8"))


def rejected_symlink():
    with tempfile.TemporaryDirectory() as directory, tempfile.TemporaryDirectory() as outside:
        target = Path(outside) / "external.json"
        target.write_text(json.dumps(BASE), encoding="utf-8")
        link = Path(directory) / "linked.json"
        try:
            link.symlink_to(target)
        except (OSError, NotImplementedError) as error:
            print(f"SKIP symlink target-profile test: {error}")
            return False
        try:
            MODULE.load(link)
        except ValueError as error:
            if "symbolic-link" in str(error):
                return True
            raise
    raise AssertionError("symbolic-link target profile was accepted")


def rejected_parent_symlink():
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        real = root / "inside" / "targets"
        real.mkdir(parents=True)
        link = root / "isa"
        try:
            link.symlink_to(root / "inside", target_is_directory=True)
        except (OSError, NotImplementedError) as error:
            print(f"SKIP parent symlink test: {error}")
            return False
        try:
            MODULE._reject_symlink_components(Path("isa/targets"), root)
        except ValueError as error:
            if "symbolic-link" in str(error):
                return True
            raise
    raise AssertionError("symlinked parent directory was accepted")


def accepted(name, value):
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / (name + ".json")
        path.write_text(json.dumps(value), encoding="utf-8")
        MODULE.load(path)


def rejected(name, mutate):
    value = copy.deepcopy(BASE)
    mutate(value)
    try:
        accepted(name, value)
    except ValueError:
        return
    raise AssertionError(f"{name}: invalid profile was accepted")

def accepted_disjoint_extension_classes():
    value = copy.deepcopy(BASE)
    value["target_cpu"]["required_extensions"] = ["SSE2"]
    value["target_cpu"]["enabled_optional_extensions"] = ["CRC32"]
    value["target_cpu"]["excluded_extensions"] = ["SVE", "LSE"]
    value["hardware_probe"] = {
        "status": "passed",
        "device": "synthetic test fixture",
        "evidence": ["fixture:disjoint-extension-classes"]
    }
    value["policy"]["physical_support_claim"] = True
    accepted("disjoint-extension-classes", value)


def rejected_raw(name, raw):
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / (name + ".json")
        path.write_text(raw, encoding="utf-8")
        try:
            MODULE.load(path)
        except ValueError:
            return
    raise AssertionError(f"{name}: invalid raw JSON was accepted")


def accepted_exact_nesting_limit():
    raw = "[" * 64 + "0" + "]" * 64
    MODULE._validate_json_nesting(raw)


def rejected_excessive_nesting():
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "deeply-nested.json"
        path.write_text("[" * 65 + "0" + "]" * 65, encoding="utf-8")
        try:
            MODULE.load(path)
        except ValueError as error:
            if "nesting exceeds" in str(error):
                return
            raise
    raise AssertionError("excessively nested JSON was accepted")


def accepted_brackets_inside_string():
    value = copy.deepcopy(BASE)
    value["profile_id"] = "[" * 80 + "]" * 80
    accepted("brackets-inside-string", value)

def accepted_escaped_quote_and_brackets_inside_string():
    value = copy.deepcopy(BASE)
    value["profile_id"] = 'brackets [ { ] } and quote " safely'
    accepted("escaped-quote-and-brackets-inside-string", value)

def accepted_even_backslash_run_before_quote():
    value = copy.deepcopy(BASE)
    value["profile_id"] = 'two backslashes \\\\ then quote " and brackets [ { ] }'
    accepted("even-backslash-run-before-quote", value)


def rejected_nesting_scan(name, raw):
    try:
        MODULE._validate_json_nesting(raw)
    except ValueError:
        return
    raise AssertionError(f"{name}: malformed JSON nesting was accepted")


def accepted_mixed_nesting():
    MODULE._validate_json_nesting('{"outer":[{"inner":[]}]}')
    

def accepted_backslash_parity_matrix():
    for count in range(9):
        value = {"profile_id": ("\\" * count) + '" [ { ] }'}
        raw = json.dumps(value)
        MODULE._validate_json_nesting(raw)
        if json.loads(raw) != value:
            raise AssertionError(f"backslash parity round-trip failed for {count}")


def accepted_exact_limit():
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "exact-limit.json"
        raw = json.dumps(BASE, separators=(",", ":")).encode("utf-8")
        if len(raw) > MODULE.MAX_PROFILE_BYTES:
            raise AssertionError("baseline profile unexpectedly exceeds limit")
        path.write_bytes(raw + b" " * (MODULE.MAX_PROFILE_BYTES - len(raw)))
        MODULE.load(path)


def rejected_oversized():
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "oversized.json"
        path.write_bytes(b" " * (MODULE.MAX_PROFILE_BYTES + 1))
        try:
            MODULE.load(path)
        except ValueError:
            return
    raise AssertionError("oversized profile was accepted")


accepted("baseline", BASE)
accepted("nfc-profile-id", {**copy.deepcopy(BASE), "profile_id": "tegra-café"})
valid_non_bmp_target = copy.deepcopy(BASE)
valid_non_bmp_target["target_cpu"].update(
    vendor="NVIDIA 🧪",
    microarchitecture="Cortex-A57 🕹️",
    soc="Tegra-X1 🧬"
)
accepted("valid-non-bmp-target-identifiers", valid_non_bmp_target)
accepted_disjoint_extension_classes()
failed_probe = copy.deepcopy(BASE)
failed_probe["hardware_probe"] = {"status": "failed", "device": "Nintendo Switch", "evidence": ["probe-log:cpu-features"]}
accepted("failed-probe-with-evidence", failed_probe)
rejected("duplicate-excluded-feature", lambda p: p["target_cpu"].update(excluded_extensions=["SVE", "SVE"]))
rejected("duplicate-required-feature", lambda p: p["target_cpu"].update(required_extensions=["BASE", "BASE"]))
rejected("duplicate-enabled-feature", lambda p: p["target_cpu"].update(enabled_optional_extensions=["CRC", "CRC"]))
rejected("blank-required-extension", lambda p: p["target_cpu"].update(required_extensions=["   "]))
rejected("tab-enabled-extension", lambda p: p["target_cpu"].update(enabled_optional_extensions=["\\t"]))
rejected("padded-excluded-extension", lambda p: p["target_cpu"].update(excluded_extensions=[" SVE "]))
rejected("unicode-space-required-extension", lambda p: p["target_cpu"].update(required_extensions=["\u00a0"]))
rejected("unicode-space-enabled-extension", lambda p: p["target_cpu"].update(enabled_optional_extensions=["\u2003"]))
rejected("unicode-space-excluded-extension", lambda p: p["target_cpu"].update(excluded_extensions=["\u2028"]))
rejected("enabled-and-excluded-feature", lambda p: p["target_cpu"].update(enabled_optional_extensions=["SVE"]))
rejected("required-and-optional-feature", lambda p: p["target_cpu"].update(required_extensions=["BASE"], enabled_optional_extensions=["BASE"]))
rejected("required-and-excluded-feature", lambda p: p["target_cpu"].update(required_extensions=["BASE"], excluded_extensions=["BASE"]))
rejected("unprobed-evidence", lambda p: p["hardware_probe"].update(evidence=["unverified"]))
rejected("failed-probe-with-enabled-optional-extension", lambda p: (
    p["target_cpu"].update(enabled_optional_extensions=["CRC32"]),
    p["hardware_probe"].update(status="failed", evidence=["probe-log:cpu-features"])
))
rejected("unperformed-probe-with-enabled-optional-extension", lambda p: (
    p["target_cpu"].update(enabled_optional_extensions=["CRC32"]),
    p["hardware_probe"].update(status="not-performed", evidence=[])
))
rejected("passed-probe-without-evidence", lambda p: p["hardware_probe"].update(status="passed"))
rejected("false-physical-claim", lambda p: p["policy"].update(physical_support_claim=True))
rejected("boolean-schema-version", lambda p: p.update(schema_version=True))
rejected("string-source-object", lambda p: p.update(source_isa=[]))
rejected("catalog-revision-object", lambda p: p["source_isa"].update(catalog_revision={"revision": "abc"}))
rejected("catalog-revision-boolean", lambda p: p["source_isa"].update(catalog_revision=True))
rejected("blank-catalog-name", lambda p: p["source_isa"].update(catalog="  "))
rejected("format-control-catalog-name", lambda p: p["source_isa"].update(catalog="x86-catalog\u200b"))
rejected("bidi-control-catalog-revision", lambda p: p["source_isa"].update(catalog_revision="rev\u202e1"))
rejected("padded-catalog-revision", lambda p: p["source_isa"].update(catalog_revision=" revision "))
rejected("non-nfc-catalog-name", lambda p: p["source_isa"].update(catalog="x86-cafe\u0301"))
rejected("non-nfc-catalog-revision", lambda p: p["source_isa"].update(catalog_revision="rev-e\u0301"))
rejected("list-catalog-scope", lambda p: p["source_isa"].update(catalog_scope=[]))
rejected("object-catalog-scope", lambda p: p["source_isa"].update(catalog_scope={}))
rejected("null-target-object", lambda p: p.update(target_cpu=None))
rejected("list-probe-object", lambda p: p.update(hardware_probe=[]))
rejected("extra-hardware-probe-field", lambda p: p["hardware_probe"].update(unreviewed_claim=True))
rejected("extra-source-isa-field", lambda p: p["source_isa"].update(unreviewed_claim=True))
rejected("extra-target-cpu-field", lambda p: p["target_cpu"].update(unreviewed_claim=True))
rejected("extra-policy-field", lambda p: p["policy"].update(unreviewed_claim=True))
rejected("invalid-later-extension-policy", lambda p: p["policy"].update(later_architecture_extensions="allow"))
rejected("non-string-later-extension-policy", lambda p: p["policy"].update(later_architecture_extensions=True))
rejected("blank-later-extension-policy", lambda p: p["policy"].update(later_architecture_extensions=""))
rejected("missing-later-extension-policy", lambda p: p["policy"].pop("later_architecture_extensions"))
rejected("non-boolean-physical-support-claim", lambda p: p["policy"].update(physical_support_claim=0))
rejected("integer-one-physical-support-claim", lambda p: p["policy"].update(physical_support_claim=1))
rejected("string-physical-support-claim", lambda p: p["policy"].update(physical_support_claim="true"))
rejected("unknown-features-not-disabled", lambda p: p["policy"].update(unknown_features="allow"))
rejected("null-unknown-features-policy", lambda p: p["policy"].update(unknown_features=None))
rejected("boolean-unknown-features-policy", lambda p: p["policy"].update(unknown_features=True))
rejected("string-policy-object", lambda p: p.update(policy="strict"))
rejected("null-status", lambda p: p.update(status=None))
rejected("list-status", lambda p: p.update(status=[]))
rejected("blank-status", lambda p: p.update(status="  "))
rejected("control-status", lambda p: p.update(status="baseline\n"))
rejected("format-control-status", lambda p: p.update(status="baseline\u200b"))
rejected("surrogate-status", lambda p: p.update(status="baseline\ud800"))
rejected("non-nfc-status", lambda p: p.update(status="cafe\u0301"))
rejected("padded-status", lambda p: p.update(status=" baseline"))
rejected("line-separator-status", lambda p: p.update(status="base\u2028line"))
rejected("paragraph-separator-status", lambda p: p.update(status="base\u2029paragraph"))
rejected("format-control-profile-id", lambda p: p.update(profile_id="tegra\u200b-x1"))
rejected("bidi-control-profile-id", lambda p: p.update(profile_id="tegra\u202e-x1"))
rejected("control-profile-id", lambda p: p.update(profile_id="tegra\n-x1"))
rejected("non-nfc-profile-id", lambda p: p.update(profile_id="tegra-cafe\u0301"))
rejected("surrogate-profile-id", lambda p: p.update(profile_id="tegra-\ud800-x1"))
rejected("surrogate-catalog-name", lambda p: p["source_isa"].update(catalog="x86-\ud800"))
rejected("surrogate-catalog-revision", lambda p: p["source_isa"].update(catalog_revision="rev-\ud800"))
rejected("list-probe-status", lambda p: p["hardware_probe"].update(status=[]))
rejected("missing-probe-device", lambda p: p["hardware_probe"].pop("device"))
rejected("non-string-probe-device", lambda p: p["hardware_probe"].update(device=[]))
rejected("blank-probe-device", lambda p: p["hardware_probe"].update(device="  "))
rejected("padded-probe-device", lambda p: p["hardware_probe"].update(device=" Nintendo Switch "))
rejected("control-character-probe-device", lambda p: p["hardware_probe"].update(device="Nintendo\nSwitch"))
rejected("c1-control-probe-device", lambda p: p["hardware_probe"].update(device="Nintendo\u0085Switch"))
rejected("c1-delete-probe-device", lambda p: p["hardware_probe"].update(device="Nintendo\u009fSwitch"))
rejected("format-control-probe-device", lambda p: p["hardware_probe"].update(device="Nintendo\u200bSwitch"))
rejected("bidi-format-probe-device", lambda p: p["hardware_probe"].update(device="Nintendo\u202eSwitch"))
rejected("surrogate-probe-device", lambda p: p["hardware_probe"].update(device="Nintendo\ud800Switch"))
rejected("non-nfc-probe-device", lambda p: p["hardware_probe"].update(device="Nintendo-cafe\u0301"))
rejected("non-nfc-probe-evidence", lambda p: p["hardware_probe"].update(evidence=["probe-cafe\u0301"]))
rejected("null-probe-status", lambda p: p["hardware_probe"].update(status=None))
rejected("boolean-probe-status", lambda p: p["hardware_probe"].update(status=True))
rejected("empty-probe-status", lambda p: p["hardware_probe"].update(status=""))
rejected("unknown-probe-status", lambda p: p["hardware_probe"].update(status="unknown"))
rejected("leading-space-probe-status", lambda p: p["hardware_probe"].update(status=" passed"))
rejected("trailing-space-probe-status", lambda p: p["hardware_probe"].update(status="passed "))
rejected("uppercase-probe-status", lambda p: p["hardware_probe"].update(status="PASSED"))
rejected("unicode-hyphen-probe-status", lambda p: p["hardware_probe"].update(status="not‐performed"))
rejected("non-string-probe-evidence", lambda p: p["hardware_probe"].update(evidence=[{"source": "probe"}]))
rejected("blank-probe-evidence", lambda p: p["hardware_probe"].update(evidence=["  "]))
rejected("padded-probe-evidence", lambda p: p["hardware_probe"].update(evidence=[" probe-log "]))
rejected("control-probe-evidence", lambda p: p["hardware_probe"].update(evidence=["probe\nlog"]))
rejected("c1-control-probe-evidence", lambda p: p["hardware_probe"].update(evidence=["probe\u0085log"]))
rejected("format-control-probe-evidence", lambda p: p["hardware_probe"].update(evidence=["probe\u200blog"]))
rejected("bidi-format-probe-evidence", lambda p: p["hardware_probe"].update(evidence=["probe\u202elog"]))
rejected("surrogate-probe-evidence", lambda p: p["hardware_probe"].update(evidence=["probe\ud800log"]))
raw = json.dumps(BASE)
rejected_raw("duplicate-top-level-key", raw.replace('"schema_version": 1,', '"schema_version": 1, "schema_version": 1,', 1))
rejected_raw("escaped-equivalent-duplicate", raw.replace('"profile_id":', '"profile_id": "shadow", "profile\\u005fid":', 1))
rejected_raw("nan-at-root", raw.replace('"schema_version": 1', '"schema_version": NaN', 1))
rejected_raw("positive-infinity-nested", raw.replace('"evidence": []', '"evidence": [Infinity]', 1))
rejected_raw("negative-infinity-nested", raw.replace('"evidence": []', '"evidence": [-Infinity]', 1))
accepted_exact_limit()
rejected_oversized()
rejected_excessive_nesting()
accepted_exact_nesting_limit()
accepted_brackets_inside_string()
accepted_escaped_quote_and_brackets_inside_string()
accepted_even_backslash_run_before_quote()
accepted_mixed_nesting()
accepted_backslash_parity_matrix()
rejected_nesting_scan("mismatched-nesting-delimiters", "[{]}")
rejected_nesting_scan("unmatched-closing-delimiter", "}]")
rejected_nesting_scan("unterminated-nesting", "[{")
rejected_nesting_scan("unterminated-string", '"unfinished')
symlink_test_passed = rejected_symlink()
parent_symlink_test_passed = rejected_parent_symlink()

rejected("format-control-target-vendor", lambda p: p["target_cpu"].update(vendor="NVIDIA\u200b"))
rejected("surrogate-target-microarchitecture", lambda p: p["target_cpu"].update(microarchitecture="Cortex-\ud800A57"))
rejected("surrogate-target-soc", lambda p: p["target_cpu"].update(soc="Tegra-\ud800X1"))
rejected("format-control-target-architecture", lambda p: p["target_cpu"].update(architecture="aarch64\u200b"))
rejected("control-target-execution-state", lambda p: p["target_cpu"].update(execution_state="EL1\n"))
rejected("surrogate-required-extension", lambda p: p["target_cpu"].update(required_extensions=["SVE\ud800"]))
rejected("format-control-optional-extension", lambda p: p["target_cpu"].update(enabled_optional_extensions=["CRC\u200b32"]))
rejected("surrogate-excluded-extension", lambda p: p["target_cpu"].update(excluded_extensions=["LSE\ud800"]))
print("target-profile validation checks passed")
print("PASS symlink target-profile rejection" if symlink_test_passed else "SKIP symlink target-profile rejection")
print("PASS parent symlink rejection" if parent_symlink_test_passed else "SKIP parent symlink rejection")
