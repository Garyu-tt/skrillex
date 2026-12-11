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
            "tokens": tokens, "modrm_domains": {"MOD": [0 if memory else 3],
                                                "REG": list(range(8)), "RM": list(range(8))},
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


    def test_late_byte_failure_withholds_all_evidence(self):
        from pathlib import Path
        from unittest.mock import patch

        forms = synthetic_forms()
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        read_bytes = Path.read_bytes
        # Last fixture is C4 VPINSRQ with a lane immediate at offset 5.
        for offset, diagnostic in ((-11, "unexpected lane immediate"),
                                   (-1, "unexpected nonzero bytes after instruction")):
            with self.subTest(offset=offset):
                def corrupt(path):
                    data = bytearray(read_bytes(path))
                    data[offset] ^= 1
                    return bytes(data)

                bad = StringIO()
                with patch.object(Path, "read_bytes", corrupt), redirect_stdout(bad):
                    with self.assertRaisesRegex(ValueError, diagnostic):
                        verify(forms)
                self.assertEqual(bad.getvalue(), "")
        retry = StringIO()
        with redirect_stdout(retry):
            verify(forms)
        self.assertEqual(retry.getvalue(), good.getvalue())


    def test_catalog_register_domains_match_assembled_operands(self):
        forms = synthetic_forms()
        # The final case is VPINSRQ from [r8], with raw REG=0 and RM=0.
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        domains = forms[-1]["patterns"][0]["modrm_domains"]
        for field in ("REG", "RM"):
            with self.subTest(field=field):
                original = domains[field]
                try:
                    domains[field] = [1]
                    bad = StringIO()
                    with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "catalog selectors disagree"):
                        verify(forms)
                    self.assertEqual(bad.getvalue(), "")
                    domains[field] = [0]
                    restricted = StringIO()
                    with redirect_stdout(restricted):
                        verify(forms)
                    self.assertEqual(restricted.getvalue(), good.getvalue())
                finally:
                    domains[field] = original
        retry = StringIO()
        with redirect_stdout(retry):
            verify(forms)
        self.assertEqual(retry.getvalue(), good.getvalue())


if __name__ == "__main__":
    unittest.main()
