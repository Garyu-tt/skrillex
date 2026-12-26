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


def rejected_raw(name, raw):
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / (name + ".json")
        path.write_text(raw, encoding="utf-8")
        try:
            MODULE.load(path)
        except ValueError:
            return
    raise AssertionError(f"{name}: invalid raw JSON was accepted")


accepted("baseline", BASE)
failed_probe = copy.deepcopy(BASE)
failed_probe["hardware_probe"] = {"status": "failed", "device": "Nintendo Switch", "evidence": ["probe-log:cpu-features"]}
accepted("failed-probe-with-evidence", failed_probe)
rejected("duplicate-excluded-feature", lambda p: p["target_cpu"].update(excluded_extensions=["SVE", "SVE"]))
rejected("enabled-and-excluded-feature", lambda p: p["target_cpu"].update(enabled_optional_extensions=["SVE"]))
rejected("unprobed-evidence", lambda p: p["hardware_probe"].update(evidence=["unverified"]))
rejected("passed-probe-without-evidence", lambda p: p["hardware_probe"].update(status="passed"))
rejected("false-physical-claim", lambda p: p["policy"].update(physical_support_claim=True))
rejected("boolean-schema-version", lambda p: p.update(schema_version=True))
rejected("string-source-object", lambda p: p.update(source_isa=[]))
rejected("null-target-object", lambda p: p.update(target_cpu=None))
rejected("list-probe-object", lambda p: p.update(hardware_probe=[]))
rejected("non-string-probe-status", lambda p: p["hardware_probe"].update(status=[]))
rejected("string-policy-object", lambda p: p.update(policy="strict"))
rejected("non-string-catalog-revision", lambda p: p["source_isa"].update(catalog_revision=7))
rejected("non-string-hardware-evidence", lambda p: p["hardware_probe"].update(evidence=[{"claim": "measured"}]))
rejected("empty-hardware-evidence-item", lambda p: p["hardware_probe"].update(evidence=[" "]))
raw = json.dumps(BASE)
rejected_raw("duplicate-top-level-key", raw[:-1] + ',"schema_version":1}')
rejected_raw("non-standard-nan", raw.replace('"coverage_complete": false', '"coverage_complete": NaN'))
print("17 target-profile validation cases passed")
