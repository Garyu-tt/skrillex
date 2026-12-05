"""Unit checks for the synthetic EFI return evidence (no guest execution)."""
import subprocess
import unittest
from test_fragment import assert_expected_return


def marker(status):
    return f"EFI return 0x{status:x}, AllocatePages=0 FreePages=0 GetMemoryMap=0 key=1\n"


class ReturnEvidenceTest(unittest.TestCase):
    def test_expected_statuses(self):
        for status in (0, 1):
            with self.subTest(status=status):
                assert_expected_return(subprocess.CompletedProcess([], status, "diagnostic\n" + marker(status), ""), status)

    def test_reject_ambiguous_or_incomplete_evidence(self):
        for status in (0, 1):
            good = marker(status)
            other = marker(1 - status)
            cases = (
                (status, ""),
                (status, "diagnostic: " + good),
                (status, other),
                (status, good + other),
                (status, good + good),
                (status, good + "EFI return malformed\n"),
                (status, f"EFI return 0x{status:x},\n"),
                (1 - status, good),
            )
            for code, output in cases:
                with self.subTest(status=status, code=code, output=output):
                    with self.assertRaises(RuntimeError):
                        assert_expected_return(subprocess.CompletedProcess([], code, output, ""), status)


if __name__ == "__main__":
    unittest.main()
