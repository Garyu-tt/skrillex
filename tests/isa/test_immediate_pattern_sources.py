# SPDX-License-Identifier: GPL-3.0-or-later
"""The immediate-byte oracle must not trust detached normalized alternatives."""
from copy import deepcopy
import unittest

from check_immediate_bytes import validate_pattern_sources


def catalog():
    return [{
        "id": "xed:synthetic",
        "fields": {"PATTERN": ["0x0F 0x78 UIMM8() UIMM8_1()", "0x0F 0x79"]},
        "patterns": [
            {"raw": "0x0F 0x78 UIMM8() UIMM8_1()",
             "tokens": ["0x0F", "0x78", "UIMM8()", "UIMM8_1()"],
             "literal_bytes": ["0X0F", "0X78"]},
            {"raw": "0x0F 0x79", "tokens": ["0x0F", "0x79"],
             "literal_bytes": ["0X0F", "0X79"]},
        ],
    }]


class ImmediatePatternSourcesTests(unittest.TestCase):
    def test_matching_patterns(self):
        for forms in (catalog(), [], [{"id": "empty", "fields": {}, "patterns": []}],
                      [{"id": "empty", "fields": {"PATTERN": []}, "patterns": []}]):
            with self.subTest(forms=forms):
                validate_pattern_sources(forms)

    def test_detached_alternatives(self):
        mutations = (
            lambda f: f.pop("fields"),
            lambda f: f["fields"].pop("PATTERN"),
            lambda f: f["fields"].update(PATTERN="0x0F"),
            lambda f: f["fields"]["PATTERN"].__setitem__(0, None),
            lambda f: f["patterns"].pop(),
            lambda f: f["patterns"].append(deepcopy(f["patterns"][0])),
            lambda f: f["patterns"].reverse(),
            lambda f: f["patterns"].__setitem__(0, None),
            lambda f: f["patterns"][0].update(raw="0x0F 0x78"),
            lambda f: f["patterns"][0].update(tokens=["0x0F", "0x78"]),
            lambda f: f["patterns"][0].update(raw="0x0F 0x78", tokens=["0x0F", "0x78"]),
            lambda f: f["patterns"][0].update(literal_bytes=["0X0F", "0X79"]),
            lambda f: f["patterns"][0].pop("literal_bytes"),
            lambda f: f["patterns"][0].pop("tokens"),
            lambda f: f.update(patterns={}),
        )
        for index, mutate in enumerate(mutations):
            with self.subTest(index=index):
                forms = catalog()
                mutate(forms[0])
                with self.assertRaisesRegex(ValueError, "source pattern"):
                    validate_pattern_sources(forms)

    def test_invalid_catalog_containers(self):
        for forms in (None, {}, [None]):
            with self.subTest(forms=forms):
                with self.assertRaises(ValueError):
                    validate_pattern_sources(forms)


class ImmediatePatternCLIIntegrationTests(unittest.TestCase):
    @staticmethod
    def complete_fixture():
        from test_immediate_bytes import fixture
        forms = fixture()
        for form in forms:
            for pattern in form["patterns"]:
                literals = pattern.get("literal_bytes", [])
                raw = " ".join([*(token.lower() for token in literals),
                                *pattern["raw"].split()])
                pattern.update(raw=raw, tokens=raw.split(), literal_bytes=literals)
            form["fields"] = {"PATTERN": [p["raw"] for p in form["patterns"]]}
        # The preflight must also cover forms outside the six assembly fixtures.
        forms.extend(catalog())
        for pattern in forms[-1]["patterns"]:
            pattern["explicit_immediate_reads"] = [
                {"rule": rule, "slot": slot,
                 "bits_by_operand_size": {"16": 8, "32": 8, "64": 8}}
                for slot, rule in enumerate(t for t in pattern["tokens"]
                                            if t in ("UIMM8()", "UIMM8_1()"))]
        return forms

    def test_cli_rejects_detached_source_before_tools(self):
        import contextlib
        import io
        import json
        from pathlib import Path
        import runpy
        import sys
        import tempfile
        from unittest.mock import patch

        script = Path(__file__).with_name("check_immediate_bytes.py")
        for index in (0, 2, 6):
            for field in ("raw", "tokens", "literal_bytes"):
                with self.subTest(index=index, field=field), tempfile.TemporaryDirectory() as tmp:
                    forms = self.complete_fixture()
                    forms[index]["patterns"][0][field] = "detached"
                    path = Path(tmp) / "catalog.json"
                    path.write_text(json.dumps({"forms": forms}), encoding="utf-8")
                    with patch.object(sys, "argv", [str(script), str(path)]), \
                            patch("subprocess.run") as run, \
                            contextlib.redirect_stdout(io.StringIO()) as output:
                        with self.assertRaisesRegex(ValueError, "source pattern"):
                            runpy.run_path(str(script), run_name="__main__")
                    run.assert_not_called()
                    self.assertEqual(output.getvalue(), "")

    def test_cli_accepts_consistent_source_and_runs_full_oracle(self):
        import contextlib
        import io
        import json
        from pathlib import Path
        import runpy
        import shutil
        import sys
        import tempfile
        from unittest.mock import patch

        if not shutil.which("as") or not shutil.which("objcopy"):
            self.skipTest("GNU binutils unavailable")
        script = Path(__file__).with_name("check_immediate_bytes.py")
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "catalog.json"
            path.write_text(json.dumps({"forms": self.complete_fixture()}), encoding="utf-8")
            with patch.object(sys, "argv", [str(script), str(path)]), \
                    contextlib.redirect_stdout(io.StringIO()) as output:
                runpy.run_path(str(script), run_name="__main__")
            self.assertEqual(len(output.getvalue().splitlines()), 63)
