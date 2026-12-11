"""Optional Linux x86-64 integration tests for the native SETcc verifier."""
import platform
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


@unittest.skipUnless(platform.system() == 'Linux' and platform.machine() == 'x86_64',
                     'native x86-64 oracle required')
class NativeSetccVerifierTest(unittest.TestCase):
    def test_fixture_selection(self):
        here = Path(__file__).resolve().parent
        source = (here / 'regression.c').read_text(encoding='utf-8')
        start = source.index('static void setcc_register_truth_fixture(void)')
        end = source.index('};', start) + 2
        fixture = source[start:end] + '\n}\n'
        decoy = fixture.replace('setcc_register_truth_fixture', 'decoy_fixture', 1)
        # Flip the first native predicate while retaining a correct earlier decoy.
        mutant = fixture.replace('0xaaaa', '0xaaab', 1)
        self.assertNotEqual(mutant, fixture)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            script = root / 'verify_setcc_native_table.py'
            shutil.copyfile(here / script.name, script)
            for text, success in [(fixture, True), (decoy + fixture, True),
                                  (decoy + mutant, False), (fixture + fixture, False),
                                  (decoy, False)]:
                with self.subTest(success=success, source=text):
                    (root / 'regression.c').write_text(text, encoding='utf-8')
                    result = subprocess.run([sys.executable, str(script)],
                                            capture_output=True, text=True, timeout=60)
                    self.assertEqual(result.returncode == 0, success,
                                     result.stdout + result.stderr)


if __name__ == '__main__':
    unittest.main()
