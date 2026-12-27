#!/usr/bin/env python3
"""Focused regressions for canonical target CPU identity fields."""
import copy
import importlib.util
import json
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    "validate_target_profiles", ROOT / "tools/isa/validate_target_profiles.py"
)
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)
BASE = json.loads(
    (ROOT / "isa/targets/tegra-x1-cortex-a57.json").read_text(encoding="utf-8")
)


def validate(value):
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "profile.json"
        path.write_text(json.dumps(value), encoding="utf-8")
        MODULE.load(path)


def assert_rejected(value, field):
    try:
        validate(value)
    except ValueError as error:
        if field not in str(error):
            raise
    else:
        raise AssertionError(f"accepted non-canonical {field}")


def main():
    validate(copy.deepcopy(BASE))
    fields = ("vendor", "microarchitecture", "soc", "architecture", "execution_state")
    invalid_values = (
        "line" + chr(0x2028) + "separator",
        "paragraph" + chr(0x2029) + "separator",
        "embedded" + chr(0x00a0) + "space",
        "thin" + chr(0x2009) + "space",
        " padded ",
        "embedded space",
        "hidden" + chr(0x200b),
        "bidi" + chr(0x202e),
        "control" + chr(0x0a) + "value",
    )
    cases = 1
    for field in fields:
        for invalid in invalid_values:
            value = copy.deepcopy(BASE)
            value["target_cpu"][field] = invalid
            assert_rejected(value, f"target_cpu.{field}")
            cases += 1

    decomposed = "Cafe" + chr(0x0301)
    for field in fields:
        value = copy.deepcopy(BASE)
        value["target_cpu"][field] = decomposed
        assert_rejected(value, f"target_cpu.{field}")
        cases += 1

    shared_cases = (
        ("profile id", lambda value: value.__setitem__("profile_id", decomposed), "profile id"),
        ("source catalog", lambda value: value["source_isa"].__setitem__("catalog", decomposed), "source catalog name and revision"),
        ("source revision", lambda value: value["source_isa"].__setitem__("catalog_revision", decomposed), "source catalog name and revision"),
        ("extension", lambda value: value["target_cpu"].__setitem__("excluded_extensions", [decomposed]), "target_cpu.excluded_extensions"),
        ("probe device", lambda value: value["hardware_probe"].__setitem__("device", decomposed), "hardware probe device"),
        ("probe evidence", lambda value: value["hardware_probe"].__setitem__("evidence", [decomposed]), "hardware probe evidence"),
    )
    ascii_space_device = copy.deepcopy(BASE)
    ascii_space_device["hardware_probe"]["device"] = "Nintendo Switch"
    assert_rejected(ascii_space_device, "hardware probe device")
    cases += 1

    for label, mutate, expected_error in shared_cases:
        value = copy.deepcopy(BASE)
        mutate(value)
        assert_rejected(value, expected_error)
        cases += 1

    # NFC is a canonical form, not an ASCII-only policy.
    composed = "Caf" + chr(0x00e9)
    value = copy.deepcopy(BASE)
    for field in fields:
        value["target_cpu"][field] = composed
    value["profile_id"] = composed
    value["source_isa"]["catalog"] = composed
    value["source_isa"]["catalog_revision"] = composed
    value["target_cpu"]["required_extensions"] = [composed + "-required"]
    value["target_cpu"]["enabled_optional_extensions"] = [composed + "-optional"]
    value["target_cpu"]["excluded_extensions"] = [composed + "-excluded"]
    value["hardware_probe"]["status"] = "passed"
    value["hardware_probe"]["device"] = composed + "-device"
    value["hardware_probe"]["evidence"] = [composed + "-evidence"]
    value["policy"]["physical_support_claim"] = True
    validate(value)
    cases += 1

    print(f"PASS canonical target and shared identifiers: {cases} cases")


if __name__ == "__main__":
    main()
