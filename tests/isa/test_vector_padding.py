# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise actual assembled vector blocks with corrupt instruction padding."""
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import shutil
import unittest
from unittest.mock import patch

from check_vector_prefix_bytes import vectors, verify
from test_vector_output import synthetic_forms


@unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils required")
class VectorPaddingTest(unittest.TestCase):
    def test_each_case_rejects_first_and_last_padding_byte_without_evidence(self):
        forms = synthetic_forms()
        cases = list(vectors())
        read_bytes = Path.read_bytes
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        self.assertEqual(len(good.getvalue().splitlines()), len(cases))
        for index, case in enumerate(cases):
            prefix, w = case[5], case[8]
            end = {0xc5: 4, 0xc4: 5, 0x62: 6}[prefix] + int(w is not None)
            for offset in (end, 15):
                with self.subTest(index=index, offset=offset):
                    def corrupt(path):
                        data = bytearray(read_bytes(path))
                        if path.name == "oracle.bin":
                            pos = 16 * index + offset
                            self.assertEqual(data[pos], 0)
                            data[pos] = 0x90
                        return bytes(data)

                    bad = StringIO()
                    with patch.object(Path, "read_bytes", corrupt), redirect_stdout(bad):
                        with self.assertRaisesRegex(ValueError, "unexpected nonzero bytes after instruction"):
                            verify(forms)
                    self.assertEqual(bad.getvalue(), "")
        retry = StringIO()
        with redirect_stdout(retry):
            verify(forms)
        self.assertEqual(retry.getvalue(), good.getvalue())


if __name__ == "__main__":
    unittest.main()
