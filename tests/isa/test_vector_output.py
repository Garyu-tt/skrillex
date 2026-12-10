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


    def test_corrupt_assembled_case_never_publishes_partial_evidence(self):
        from pathlib import Path
        import subprocess
        from unittest.mock import patch

        forms = synthetic_forms()
        cases = list(vectors())
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        self.assertEqual(len(good.getvalue().splitlines()), len(cases))
        real_run = subprocess.run
        for index in (0, len(cases) // 2, len(cases) - 1):
            with self.subTest(case=index):
                def corrupt_after_assembly(args, **kwargs):
                    result = real_run(args, **kwargs)
                    if args[0] == "objcopy":
                        path = Path(args[-1])
                        blob = bytearray(path.read_bytes())
                        blob[index * 16] ^= 1
                        path.write_bytes(blob)
                    return result

                bad = StringIO()
                with patch("check_vector_prefix_bytes.subprocess.run", side_effect=corrupt_after_assembly), \
                        redirect_stdout(bad), self.assertRaisesRegex(ValueError, "expected prefix"):
                    verify(forms)
                self.assertEqual(bad.getvalue(), "")
        retry = StringIO()
        with redirect_stdout(retry):
            verify(forms)
        self.assertEqual(retry.getvalue(), good.getvalue())


if __name__ == "__main__":
    unittest.main()
