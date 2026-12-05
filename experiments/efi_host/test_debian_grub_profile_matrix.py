"""Package-free Linux CLI profile contract; no signature or guest execution."""
from itertools import combinations
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


class ProfileMatrix(unittest.TestCase):
    def test_all_flag_sets(self):
        tool = Path(__file__).with_name("debian_grub_preflight.py")
        flags = ("--map-only", "--large-arena", "--first-entry",
                 "--extended-entry", "--next-service")
        # Existing contract permits the combined inspection flags; all
        # execution profiles are mutually exclusive with other profiles.
        allowed = {(), *((flag,) for flag in flags), flags[:2]}
        with tempfile.TemporaryDirectory() as temp:
            image = Path(temp) / "missing-image.efi"
            ca = Path(temp) / "missing-ca.der"
            for size in range(len(flags) + 1):
                for selected in combinations(flags, size):
                    with self.subTest(flags=selected):
                        result = subprocess.run(
                            [sys.executable, str(tool), str(image), str(ca), *selected],
                            capture_output=True, text=True, timeout=15,
                        )
                        self.assertEqual(result.stdout, "")
                        if selected in allowed:
                            self.assertEqual(result.returncode, 1, result.stderr)
                            self.assertIn("Preflight rejected:", result.stderr)
                            self.assertIn(ca.name, result.stderr)
                            self.assertNotIn(image.name, result.stderr)
                        else:
                            self.assertEqual(result.returncode, 2, result.stderr)
                            self.assertIn("select one execution or inspection profile", result.stderr)
                            self.assertNotIn("Preflight rejected:", result.stderr)
                            self.assertNotIn(ca.name, result.stderr)
                        self.assertFalse(image.exists())
                        self.assertFalse(ca.exists())


if __name__ == "__main__":
    unittest.main()
