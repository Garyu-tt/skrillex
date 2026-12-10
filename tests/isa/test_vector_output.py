# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify that the vector oracle never emits successful case IDs on failure."""
from contextlib import redirect_stdout
from io import StringIO
import shutil
import unittest

from check_vector_prefix_bytes import vectors, verify


def synthetic_forms():
    forms = []
    seen = set()
    pp = {"VADDPS": 0, "VADDPD": 1, "VADDSS": 2, "VADDSD": 3,
          "VPEXTRD": 1, "VPEXTRQ": 1, "VPINSRD": 1, "VPINSRQ": 1}
    for _, marker, name, packed, memory, _, vl, _, w in vectors():
        key = (marker, name, memory, vl)
        if key in seen:
            continue
        seen.add(key)
        tokens = [marker, ("VL128", "VL256", "VL512")[vl]]
        forms.append({"iclass": name, "id": str(len(forms)), "patterns": [{
            "tokens": tokens, "modrm_domains": {"MOD": [0 if memory else 3]},
            "explicit_xed_w": w, "encoded_pp": pp[name], "explicit_xed_vl": vl}]})
    return forms


@unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils required")
class VectorOutputTest(unittest.TestCase):
    def test_success_and_late_catalog_failure(self):
        forms = synthetic_forms()
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        self.assertEqual(len(good.getvalue().splitlines()), len(list(vectors())))
        # The final catalog entry is needed only for the very last case.
        bad = StringIO()
        with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "catalog selectors disagree"):
            verify(forms[:-1])
        self.assertEqual(bad.getvalue(), "")
        retry = StringIO()
        with redirect_stdout(retry):
            verify(forms)
        self.assertEqual(retry.getvalue(), good.getvalue())


    def test_late_machine_byte_corruption_withholds_all_evidence(self):
        from pathlib import Path
        import subprocess
        from unittest.mock import patch

        forms = synthetic_forms()
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        real_run = subprocess.run
        # Mutate the actual objcopy output, not the expected catalog or decoder.
        # The final case is a 3-byte VEX lane instruction with a one-byte immediate.
        for offset, mask, message in ((0, 1, "expected prefix"),
                                      (5, 1, "unexpected lane immediate"),
                                      (15, 1, "unexpected nonzero bytes")):
            with self.subTest(offset=offset):
                def corrupt(args, *pos, **kw):
                    result = real_run(args, *pos, **kw)
                    if args[0] == "objcopy":
                        path = Path(args[-1])
                        data = bytearray(path.read_bytes())
                        self.assertEqual(len(data), 16 * len(list(vectors())))
                        data[len(data) - 16 + offset] ^= mask
                        path.write_bytes(data)
                    return result

                bad = StringIO()
                with patch("check_vector_prefix_bytes.subprocess.run", side_effect=corrupt), \
                        redirect_stdout(bad), self.assertRaisesRegex(ValueError, message):
                    verify(forms)
                self.assertEqual(bad.getvalue(), "")
        retry = StringIO()
        with redirect_stdout(retry):
            verify(forms)
        self.assertEqual(retry.getvalue(), good.getvalue())


if __name__ == "__main__":
    unittest.main()
