"""Synthetic controls for strict x87 command and transport receipts."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest
from tools import verify_x87_softfloat_evidence as verifier


class ReceiptTypes(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        digest = hashlib.sha256(b"").hexdigest()
        for stream in ("stdout", "stderr"):
            (self.root / f"probe.{stream}").write_bytes(b"")
        self.command = dict(name="probe", argv=["make", ""], exit_code=0,
                            expected_exit=0, stdout_sha256=digest, stderr_sha256=digest)

    def verify_command(self, **changes):
        (self.root / "commands.json").write_text(json.dumps([self.command | changes]))
        return verifier.commands(self.root, ["probe"])

    def test_valid_command(self):
        self.assertEqual(self.verify_command()["probe"], self.command)

    def test_expected_exit_must_be_integer(self):
        for value in (False, 0.0):
            with self.subTest(value=value), self.assertRaisesRegex(ValueError, "expected exit"):
                self.verify_command(expected_exit=value)

    def test_argv_must_contain_real_arguments(self):
        for argv in ([1], ["make", None], ["make", "a\x00b"], ["", "make"]):
            with self.subTest(argv=argv), self.assertRaisesRegex(ValueError, "argv"):
                self.verify_command(argv=argv)

    def receipt(self, text):
        return verifier.tool_receipt({"isError": False, "content": [{"text": text}]})

    def test_valid_transport(self):
        self.assertEqual(self.receipt('{"code":0,"stdout":"{\\"ok\\":true}"}'), {"ok": True})

    def test_transport_exit_must_be_integer(self):
        for code in ("false", "0.0"):
            with self.subTest(code=code), self.assertRaisesRegex(ValueError, "transport command status"):
                self.receipt('{"code":' + code + ',"stdout":"{}"}')

    def test_transport_rejects_duplicate_keys_at_both_layers(self):
        for value in ('{"code":1,"code":0,"stdout":"{}"}',
                      json.dumps({"code": 0, "stdout": '{"pid":1,"pid":2}'})):
            with self.subTest(value=value), self.assertRaisesRegex(ValueError, "duplicate JSON key"):
                self.receipt(value)


if __name__ == "__main__":
    unittest.main()
