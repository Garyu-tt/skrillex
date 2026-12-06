# SPDX-License-Identifier: GPL-2.0-or-later
import hashlib
import json
import tempfile
import unittest
from pathlib import Path
from tools.factory_intake import audit, lookup, read_pinned

REGISTRY = json.loads(Path("tools/factory-intake-r112.json").read_text())

class IntakeLookup(unittest.TestCase):
    def test_current_blocker(self):
        self.assertEqual(lookup("66 c1 eb 04", REGISTRY), ["amd64.group2.immediate-register"])
    def test_register_shift(self):
        for raw in ("d0 e8","d2 f8","66 d1 e0","66 41 d3 eb"):
            self.assertEqual(lookup(raw, REGISTRY), ["amd64.group2.narrow-register-one-cl"])
    def test_rejected(self):
        for raw in ("","66 c1 eb","66 c1 2b 04","f0 66 c1 eb 04","c1 f0 04","66 c0 e8 04",
                    "d1 e0","66 48 d1 e0","66 c1 eb 04 90","d0 c0"):
            self.assertEqual(lookup(raw, REGISTRY), [])

class IntakeEvidence(unittest.TestCase):
    def test_pinned_bytes(self):
        with tempfile.TemporaryDirectory() as tmp:
            for name in ("manifest.json", "coverage.json", "r61-shift-summary.json"):
                path = Path(tmp) / name
                data = b'{"value":1}'
                expected = hashlib.sha256(data).hexdigest()
                path.write_bytes(data)
                self.assertEqual(read_pinned(path, expected), {"value": 1})
                for changed in (data + b" ", b'{"value":2}', b'not json'):
                    with self.subTest(name=name, changed=changed):
                        path.write_bytes(changed)
                        with self.assertRaisesRegex(ValueError, name.replace(".", r"\.") + " hash"):
                            read_pinned(path, expected)

    def test_audit_rejects_unpinned_manifest_before_bundle(self):
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp)
            (archive / "manifest.json").write_text("{}", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, r"manifest\.json hash"):
                audit(archive, archive, REGISTRY)
