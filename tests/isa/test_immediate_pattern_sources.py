# SPDX-License-Identifier: GPL-3.0-or-later
"""The immediate-byte oracle must not trust detached normalized alternatives."""
from copy import deepcopy
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

from check_immediate_bytes import validate_pattern_sources
from test_immediate_bytes import fixture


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

    @unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils unavailable")
    def test_cli_rejects_missing_nonfixture_alternative_without_evidence(self):
        forms = fixture()
        for form in forms:
            for pattern in form["patterns"]:
                literals = pattern.get("literal_bytes", [])
                raw = " ".join([*(token.lower() for token in literals), pattern["raw"]]).strip()
                pattern.update(raw=raw, tokens=raw.split(), literal_bytes=literals)
            form["fields"] = {"PATTERN": [p["raw"] for p in form["patterns"]]}
        extra = {
            "id": "xed:nonfixture",
            "fields": {"PATTERN": ["0x90"]},
            "patterns": [{"raw": "0x90", "tokens": ["0x90"],
                          "literal_bytes": ["0X90"], "explicit_immediate_reads": []}],
        }
        forms.append(extra)
        cli = Path(__file__).with_name("check_immediate_bytes.py")
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "catalog.json"
            path.write_text(json.dumps({"forms": forms}))
            command = [sys.executable, str(cli), str(path)]
            valid = subprocess.run(command, capture_output=True, text=True, timeout=30)
            self.assertEqual(valid.returncode, 0, valid.stderr)
            self.assertEqual(len(valid.stdout.splitlines()), 63)
            extra["patterns"].clear()
            path.write_text(json.dumps({"forms": forms}))
            invalid = subprocess.run(command, capture_output=True, text=True, timeout=30)
            self.assertNotEqual(invalid.returncode, 0)
            self.assertIn("source pattern count or shape mismatch", invalid.stderr)
            self.assertEqual(invalid.stdout, "")
