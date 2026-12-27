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


def main():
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
