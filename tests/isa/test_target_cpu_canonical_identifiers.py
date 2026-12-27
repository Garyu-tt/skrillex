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
    invalid_values = ("line\\u2028separator", "paragraph\\u2029separator", "embedded\\u00a0space", "thin\\u2009space", " padded ", "hidden\\u200b", "bidi\\u202e", "control\\nvalue")
    cases = 1
    for field in fields:
        for invalid in invalid_values:
            value = copy.deepcopy(BASE)
            value["target_cpu"][field] = invalid
            assert_rejected(value, f"target_cpu.{field}")
            cases += 1
    decomposed = "Cafe\\u0301"
    for field in fields:
        value = copy.deepcopy(BASE)
        value["target_cpu"][field] = decomposed
        assert_rejected(value, f"target_cpu.{field}")
        cases += 1

    # NFC is shared by all identifier-bearing profile locations.
    shared_cases = (
        ("profile_id", lambda value: value.__setitem__("profile_id", decomposed), "profile id"),
        ("source_isa.catalog", lambda value: value["source_isa"].__setitem__("catalog", decomposed), "source catalog name and revision"),
        ("source_isa.catalog_revision", lambda value: value["source_isa"].__setitem__("catalog_revision", decomposed), "source catalog name and revision"),
        ("target_cpu.excluded_extensions", lambda value: value["target_cpu"].__setitem__("excluded_extensions", [decomposed]), "target_cpu.excluded_extensions"),
        ("hardware_probe.device", lambda value: value["hardware_probe"].__setitem__("device", decomposed), "hardware probe device"),
        ("hardware_probe.evidence", lambda value: value["hardware_probe"].__setitem__("evidence", [decomposed]), "hardware probe evidence"),
    )
    for label, mutate, expected_error in shared_cases:
        value = copy.deepcopy(BASE)
        mutate(value)
        assert_rejected(value, expected_error)
        cases += 1

    print(f"PASS canonical target and shared identifiers: {cases} cases")



    validate(copy.deepcopy(BASE))
    fields = ("vendor", "microarchitecture", "soc", "architecture", "execution_state")
    invalid_values = ("line\u2028separator", "paragraph\u2029separator", "embedded\u00a0space", "thin\u2009space", " padded ", "hidden\u200b", "bidi\u202e", "control\nvalue")
    for field in fields:
        for invalid in invalid_values:
            value = copy.deepcopy(BASE)
            value["target_cpu"][field] = invalid
            try:
                validate(value)
            except ValueError as error:
                if f"target_cpu.{field}" not in str(error):
                    raise
            else:
                raise AssertionError(f"accepted non-canonical target_cpu.{field}: {invalid!r}")
    decomposed = "Cafe\u0301"
    for field in fields:
        value = copy.deepcopy(BASE)
        value["target_cpu"][field] = decomposed
        try:
            validate(value)
        except ValueError as error:
            if f"target_cpu.{field}" not in str(error):
                raise
        else:
            raise AssertionError(f"accepted non-NFC target_cpu.{field}: {decomposed!r}")
    print(f"PASS canonical target CPU identifiers: {1 + len(fields) * (len(invalid_values) + 1)} cases")


if __name__ == "__main__":
    main()
