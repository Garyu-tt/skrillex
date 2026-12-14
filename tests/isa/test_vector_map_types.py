# SPDX-License-Identifier: GPL-3.0-or-later
"""The assembler oracle must not accept numeric lookalikes as map IDs."""
import contextlib
import io
from pathlib import Path
import unittest
from unittest.mock import patch

import check_vector_prefix_bytes as oracle


class VectorMapTypes(unittest.TestCase):
    def test_exact_integer_map(self):
        # Single-instruction GNU as fixtures, padded to the oracle's 16-byte stride.
        fixtures = (
            ("VV1", "VADDPS", 1, "c5f058c2"),
            ("EVV", "VADDPS", 1, "62f1740858c2"),
            ("XOPV", "VPROTB", 8, "8fe878c0ca01"),
            ("XOPV", "VFRCZPS", 9, "8fe97880ca"),
            ("XOPV", "BEXTR_XOP", 10, "8f4a7810c901010000"),
        )
        for marker, name, number, encoded in fixtures:
            case = next(c for c in oracle.vectors()
                        if c[1:3] == (marker, name) and not c[4])
            pattern = {"tokens": [marker, "VL128"], "literal_bytes": [f"0X{case[7]:02X}"],
                       "modrm_domains": {"MOD": [3]}, "explicit_xed_w": 0,
                       "encoded_pp": 0, "explicit_xed_vl": 0}
            forms = [{"id": "synthetic-map", "iclass": name, "patterns": [pattern]}]

            def tool(args, **kwargs):
                if args[0] == "objcopy":
                    Path(args[-1]).write_bytes(bytes.fromhex(encoded).ljust(16, b"\0"))

            with patch.object(oracle, "vectors", return_value=[case]), \
                 patch.object(oracle.subprocess, "run", side_effect=tool), \
                 contextlib.redirect_stdout(io.StringIO()):
                pattern["explicit_xed_map"] = number
                oracle.verify(forms)
                for invalid in (float(number), True, str(number), None, number + 1):
                    with self.subTest(marker=marker, name=name, invalid=repr(invalid)):
                        pattern["explicit_xed_map"] = invalid
                        with self.assertRaisesRegex(ValueError, "catalog selectors disagree"):
                            oracle.verify(forms)
                pattern["explicit_xed_map"] = number
                oracle.verify(forms)
