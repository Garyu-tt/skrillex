"""Host-only tests for the EFI CLI evidence gate, including Python -O."""
import subprocess
import unittest
from test_input import require_result, require_payload_fit


class InputContract(unittest.TestCase):
    def test_result(self):
        for status in (0, 2):
            for actual, stdout, stderr, accepted in (
                (status, "expected", "", True),
                (status, "", "expected", True),
                (status, "unrelated", "", False),
                (status, "expec", "ted", False),
                (1, "expected", "", False),
                (-9, "expected", "", False),
            ):
                with self.subTest(status=status, actual=actual, stdout=stdout, stderr=stderr):
                    result = subprocess.CompletedProcess(["runner"], actual, stdout, stderr)
                    if accepted:
                        require_result(result, status, "expected")
                    else:
                        with self.assertRaisesRegex(RuntimeError, "EFI CLI evidence mismatch"):
                            require_result(result, status, "expected")

    def test_payload_bound(self):
        require_payload_fit(b"\0" * 512, 512)
        require_payload_fit(b"\0" * 511, 512)
        with self.assertRaisesRegex(RuntimeError, "EFI fixture payload exceeds"):
            require_payload_fit(b"\0" * 513, 512)


if __name__ == "__main__":
    unittest.main()
