# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic catalog regression for the real GNU assembler oracle."""
import contextlib
import io
import shutil
import unittest

from check_vector_prefix_bytes import verify


def catalog():
    forms = []
    for name, pp in (("VADDPS", 0), ("VADDPD", 1), ("VADDSS", 2), ("VADDSD", 3)):
        packed = name in ("VADDPS", "VADDPD")
        for marker in ("VV1", "EVV"):
            for vl in range((2 if marker == "VV1" else 3) if packed else 1):
                forms.append({"id": f"{name}-{marker}-{vl}", "iclass": name, "patterns": [{
                    "tokens": [marker, ("VL128", "VL256", "VL512")[vl]],
                    "modrm_domains": {"MOD": [0, 3], "REG": [0], "RM": [0, 2]},
                    "explicit_xed_w": None if marker == "VV1" else int(name in ("VADDPD", "VADDSD")),
                    "encoded_pp": pp, "explicit_xed_vl": vl,
                }]})
    for name in ("VPEXTRD", "VPEXTRQ", "VPINSRD", "VPINSRQ"):
        extract = name.startswith("VPEXTR")
        forms.append({"id": name, "iclass": name, "patterns": [{
            "tokens": ["VV1"], "modrm_domains": {"MOD": [0, 3], "REG": [int(extract)], "RM": [0, 1]},
            "explicit_xed_w": int(name.endswith("Q")), "encoded_pp": 1, "explicit_xed_vl": 0,
        }]})
    return forms


@unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU assembler and objcopy required")
class VectorModrmDomainsTest(unittest.TestCase):
    def test_all_fields_and_atomic_failure(self):
        for field, invalid in (("MOD", [0.0, 3.0]), ("REG", [False]), ("RM", [False, True]),
                               ("REG", [2]), ("RM", [2]), ("RM", [0, 1, 8]), ("REG", None)):
            with self.subTest(field=field, invalid=invalid):
                forms = catalog()
                forms[-1]["patterns"][0]["modrm_domains"][field] = invalid
                output = io.StringIO()
                with contextlib.redirect_stdout(output), self.assertRaises(ValueError):
                    verify(forms)
                self.assertEqual(output.getvalue(), "")
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            verify(catalog())
        self.assertEqual(len(output.getvalue().splitlines()), 48)


if __name__ == "__main__":
    unittest.main()
