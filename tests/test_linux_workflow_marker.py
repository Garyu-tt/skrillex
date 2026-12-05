"""Offline regression for the checked-in diagnostic scanner; no guest or network.

Run with python3 tests/test_linux_workflow_marker.py on a Bash/Python host.
"""
import re
import shutil
import subprocess
import tempfile
import textwrap
import unittest
from pathlib import Path


WORKFLOW = Path(__file__).resolve().parents[1] / ".github/workflows/linux-real-replay.yml"
MARKER = b"SKRILLEX_INIT_OK"


@unittest.skipUnless(shutil.which("bash") and shutil.which("python3"), "requires Bash and Python 3")
class MarkerWorkflowTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        source = WORKFLOW.read_text(encoding="utf-8")
        matches = re.findall(r"^          scan_init_marker\(\) \{\n.*?^          \}\n", source, re.M | re.S)
        if len(matches) != 1:
            raise AssertionError("expected exactly one workflow scanner function")
        cls.scanner = textwrap.dedent(matches[0])

    def invoke(self, primary, fallback):
        with tempfile.TemporaryDirectory(prefix="skrillex-marker-") as directory:
            root = Path(directory)
            for name, payload in (("serial.log", primary), ("short-serial.log", fallback)):
                if payload is not None:
                    (root / name).write_bytes(payload)
            result = subprocess.run(
                ["bash", "-euo", "pipefail", "-c", self.scanner +
                 "scan_init_marker serial.log LINUX_INIT_MARKER\n"
                 "scan_init_marker short-serial.log SHORT_LINUX_INIT_MARKER\n"
                 "echo finished\n"],
                cwd=root, capture_output=True, text=True, timeout=15,
            )
            receipt = (root / "result.txt").read_text(encoding="utf-8")
            for name, payload in (("serial.log", primary), ("short-serial.log", fallback)):
                if payload is not None:
                    self.assertEqual((root / name).read_bytes(), payload)
            return result, receipt

    def test_complete_line_and_chunk_boundaries(self):
        cases = [
            (MARKER + b"\n", True), (MARKER + b"\r\n", True),
            (MARKER, False), (MARKER + b"\r", False),
            (b" " + MARKER + b"\n", False), (MARKER + b" extra\n", False),
            (b"x" * 64 + MARKER + b"\n", False),
            (b"x" * 128 + MARKER + b"\r\n", False),
            (b"x" * 63 + b"\n" + MARKER + b"\n", True),
            (b"x" * 64 + b"\n" + MARKER + b"\r\n", True),
            (b"\xff" * 65536 + b"\n" + MARKER + b"\n", True),
            (b"", False),
        ]
        for data, observed in cases:
            with self.subTest(length=len(data), observed=observed):
                opposite = b"" if observed else MARKER + b"\n"
                result, receipt = self.invoke(data, opposite)
                self.assertEqual(result.returncode, 0, result.stderr)
                expected = ("LINUX_INIT_MARKER=" + ("observed" if observed else "not_observed") + "\n" +
                            "SHORT_LINUX_INIT_MARKER=" + ("not_observed" if observed else "observed") + "\n")
                self.assertEqual(receipt, expected)
                self.assertEqual(result.stdout, expected + "finished\n")

    def test_scan_error_stops_without_inheriting_other_marker(self):
        for primary, fallback, expected in [
            (None, MARKER + b"\n", "LINUX_INIT_MARKER=scan_error\n"),
            (MARKER + b"\n", None, "LINUX_INIT_MARKER=observed\nSHORT_LINUX_INIT_MARKER=scan_error\n"),
        ]:
            with self.subTest(primary_missing=primary is None):
                result, receipt = self.invoke(primary, fallback)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(receipt, expected)
                self.assertEqual(result.stdout, expected)
                self.assertIn("FileNotFoundError", result.stderr)


if __name__ == "__main__":
    unittest.main()
