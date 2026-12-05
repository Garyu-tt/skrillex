# SPDX-License-Identifier: GPL-3.0-or-later
"""Destination I/O contract of the SPIR-V importer (no external corpus)."""
from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))
from tools.isa import import_spirv


class SpirvImportDestinationTests(unittest.TestCase):
    def test_destination_errors_and_recovery(self):
        # Isolate the CLI destination handling from grammar normalization and Git.
        catalog = {"statistics": {"instructions": 2, "operand_kinds": 7, "enumerants": 3},
                   "grammar": {"major_version": 1, "minor_version": 6, "revision": 1}}
        data = import_spirv.canonical_json_bytes(catalog)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            target = root / "catalog.json"
            blocked = root / "blocked"
            blocked.write_bytes(b"sentinel")
            target.write_bytes(data)
            args = ["--spirv-headers-root", str(root), "--source-lock", str(root / "lock.json")]
            with (patch.object(import_spirv, "load_json", return_value={}),
                  patch.object(import_spirv, "require_source_lock", return_value={"revision": "0" * 40}),
                  patch.object(import_spirv, "_git_revision", return_value=None),
                  patch.object(import_spirv, "build_catalog", return_value=catalog)):
                def invoke(mode, path, expected):
                    out, err = StringIO(), StringIO()
                    with redirect_stdout(out), redirect_stderr(err):
                        self.assertEqual(import_spirv.main(args + [mode, str(path)]), expected)
                    if expected:
                        self.assertEqual(out.getvalue(), "")
                        self.assertTrue(err.getvalue().startswith("error: "), err.getvalue())
                    else:
                        self.assertEqual(err.getvalue(), "")
                        self.assertIn("Imported 2 SPIR-V instructions", out.getvalue())
                with self.subTest(fault="blocked-parent"):
                    invoke("--output", blocked / "out.json", 2)
                    self.assertEqual(blocked.read_bytes(), b"sentinel")
                with self.subTest(fault="directory-output"):
                    invoke("--output", root, 2)
                with self.subTest(fault="check-read"):
                    original = Path.read_bytes
                    def fail(path):
                        if path == target:
                            raise PermissionError("synthetic check-read refusal")
                        return original(path)
                    with patch.object(Path, "read_bytes", fail):
                        invoke("--check", target, 2)
                    self.assertEqual(target.read_bytes(), data)
                with self.subTest(control="write"):
                    invoke("--output", target, 0)
                    self.assertEqual(target.read_bytes(), data)
                with self.subTest(control="check"):
                    invoke("--check", target, 0)


if __name__ == "__main__":
    unittest.main()
