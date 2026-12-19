"""Regression controls for unambiguous SoftFloat evidence JSON."""
import importlib.util
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location(
    "verifier", Path(__file__).resolve().parents[1] / "tools/verify_softfloat_evidence.py")
verifier = importlib.util.module_from_spec(spec)
spec.loader.exec_module(verifier)


class EvidenceJsonTests(unittest.TestCase):
    def test_clean_result(self):
        verifier.check_result(verifier.EVIDENCE / "host-oracle.stdout", True)

    def test_duplicate_status(self):
        raw = (verifier.EVIDENCE / "host-oracle.stdout").read_text().strip().splitlines()[-1]
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "result"
            path.write_text(raw.replace("{", '{"status":"FAIL",', 1))
            with self.assertRaises(ValueError):
                verifier.check_result(path, True)

    def test_nested_duplicate(self):
        with self.assertRaises(ValueError):
            verifier.strict_json('{"items":[{"exit":1,"exit":0}]}')

    def test_equal_duplicate(self):
        with self.assertRaises(ValueError):
            verifier.strict_json('{"status":"PASS","status":"PASS"}')

    def test_non_json_constants(self):
        for constant in ("NaN", "Infinity", "-Infinity"):
            with self.subTest(constant=constant), self.assertRaises(ValueError):
                verifier.strict_json('{"value":' + constant + '}')


if __name__ == "__main__":
    unittest.main()
