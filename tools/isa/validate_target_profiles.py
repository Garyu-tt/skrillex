#!/usr/bin/env python3
"""Validate conservative, machine-readable source/target ISA profiles."""
import copy
import json
import re
import sys
from pathlib import Path

TOP_LEVEL = {"schema_version", "profile_id", "status", "source_isa", "target_cpu", "hardware_probe", "policy"}
EXTENSION_FIELDS = ("required_extensions", "enabled_optional_extensions", "excluded_extensions")


def require_object(value, name):
    if not isinstance(value, dict):
        raise ValueError(f"{name} must be an object")
    return value


def validate_value(value, source="<memory>"):
    value = require_object(value, source)
    if set(value) != TOP_LEVEL:
        raise ValueError(f"{source}: top-level keys differ: missing={sorted(TOP_LEVEL-set(value))}, extra={sorted(set(value)-TOP_LEVEL)}")
    if type(value["schema_version"]) is not int or value["schema_version"] != 1:
        raise ValueError(f"{source}: invalid schema version")
    if not isinstance(value["profile_id"], str) or not value["profile_id"].strip():
        raise ValueError(f"{source}: invalid profile id")
    if value["status"] != "conservative-baseline":
        raise ValueError(f"{source}: unsupported profile status")

    source_isa = require_object(value["source_isa"], f"{source}: source_isa")
    scope = source_isa.get("catalog_scope")\n    if source_isa.get("architecture") != "x86-64" or not isinstance(scope, str) or scope not in {"base", "all"}:
        raise ValueError(f"{source}: unsupported source ISA declaration")
    revision = source_isa.get("catalog_revision")
    if not isinstance(revision, str) or re.fullmatch(r"[0-9a-f]{40}", revision) is None:
        raise ValueError(f"{source}: source catalog revision must be a full lowercase Git object id")
    if type(source_isa.get("coverage_complete")) is not bool:
        raise ValueError(f"{source}: source catalog completeness must be boolean")

    target = require_object(value["target_cpu"], f"{source}: target_cpu")
    for key in ("vendor", "microarchitecture", "soc", "architecture", "execution_state"):
        if not isinstance(target.get(key), str) or not target[key].strip():
            raise ValueError(f"{source}: target_cpu.{key} is required")
    for key in EXTENSION_FIELDS:
        items = target.get(key)
        if not isinstance(items, list) or any(not isinstance(item, str) or not item or item != item.strip() for item in items):
            raise ValueError(f"{source}: target_cpu.{key} must contain non-empty trimmed strings")
        if len(items) != len(set(items)):
            raise ValueError(f"{source}: duplicate target_cpu.{key} entries")
    if set(target["enabled_optional_extensions"]) & set(target["excluded_extensions"]):
        raise ValueError(f"{source}: an extension cannot be enabled and excluded")

    probe = require_object(value["hardware_probe"], f"{source}: hardware_probe")
    status = probe.get("status")
    evidence = probe.get("evidence")
    if not isinstance(status, str) or status not in {"not-performed", "passed", "failed"} or not isinstance(evidence, list):
        raise ValueError(f"{source}: invalid hardware probe record")
    if any(not isinstance(item, str) or not item.strip() for item in evidence):
        raise ValueError(f"{source}: hardware probe evidence entries must be non-empty strings")
    if not isinstance(probe.get("device"), str) or not probe["device"].strip():
        raise ValueError(f"{source}: hardware probe device is required")

    policy = require_object(value["policy"], f"{source}: policy")
    claim = policy.get("physical_support_claim")
    if policy.get("unknown_features") != "disabled" or type(claim) is not bool or claim is not (status == "passed"):
        raise ValueError(f"{source}: policy must not claim unprobed physical support")
    if policy.get("later_architecture_extensions") != "reject-unless-probed-and-qualified":
        raise ValueError(f"{source}: later architecture extension policy is not conservative")
    if status != "passed" and (target["enabled_optional_extensions"] or evidence):
        raise ValueError(f"{source}: optional features/evidence require a passed physical probe")
    if status == "passed" and not evidence:
        raise ValueError(f"{source}: passed hardware probe requires evidence")
    return value


def load(path: Path):
    return validate_value(json.loads(path.read_text(encoding="utf-8")), str(path))


def self_test():
    profile = {
        "schema_version": 1, "profile_id": "test", "status": "conservative-baseline",
        "source_isa": {"architecture": "x86-64", "catalog": "intel-xed",
                       "catalog_revision": "65b44abb914477fa25fbe78f0dcc6abd4d6586f1",
                       "catalog_scope": "base", "coverage_complete": False},
        "target_cpu": {"vendor": "Arm", "microarchitecture": "Cortex-A57", "soc": "Tegra X1",
                       "architecture": "ARMv8-A", "execution_state": "A64",
                       "required_extensions": [], "enabled_optional_extensions": [], "excluded_extensions": ["SVE", "LSE"]},
        "hardware_probe": {"status": "not-performed", "device": "Nintendo Switch", "evidence": []},
        "policy": {"unknown_features": "disabled",
                   "later_architecture_extensions": "reject-unless-probed-and-qualified",
                   "physical_support_claim": False},
    }
    validate_value(profile)
    cases = []
    def rejected(label, mutate):
        candidate = copy.deepcopy(profile)
        mutate(candidate)
        try:
            validate_value(candidate, label)
        except (ValueError, TypeError):
            cases.append(label)
            return
        raise AssertionError(f"invalid profile accepted: {label}")
    rejected("boolean schema version", lambda p: p.__setitem__("schema_version", True))
    rejected("non-object source", lambda p: p.__setitem__("source_isa", []))
    rejected("non-object target", lambda p: p.__setitem__("target_cpu", None))
    rejected("non-object probe", lambda p: p.__setitem__("hardware_probe", "passed"))\n    rejected("non-string probe status", lambda p: p["hardware_probe"].__setitem__("status", []))\n    rejected("non-string source scope", lambda p: p["source_isa"].__setitem__("catalog_scope", []))
    rejected("non-object policy", lambda p: p.__setitem__("policy", []))
    rejected("unhashable extension entry", lambda p: p["target_cpu"]["required_extensions"].append([]))
    rejected("whitespace extension entry", lambda p: p["target_cpu"]["excluded_extensions"].append(" "))
    rejected("short catalog revision", lambda p: p["source_isa"].__setitem__("catalog_revision", "deadbeef"))
    rejected("non-string evidence", lambda p: p["hardware_probe"]["evidence"].append(7))
    rejected("string physical support claim", lambda p: p["policy"].__setitem__("physical_support_claim", "false"))
    return cases


def main():
    cases = self_test()
    print(f"PASS {len(cases) + 1} target-profile validator self-tests")
    paths = sorted(Path("isa/targets").glob("*.json"))
    if not paths:
        raise SystemExit("no target profiles found")
    for path in paths:
        load(path)
        print(f"PASS {path}")
    print(f"{len(paths)} target profiles validated")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, json.JSONDecodeError) as error:
        print(error, file=sys.stderr)
        raise SystemExit(1)
