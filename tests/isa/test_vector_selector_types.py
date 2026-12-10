# SPDX-License-Identifier: GPL-3.0-or-later
"""Regression for exact JSON selector types in the assembler oracle."""
import contextlib
import io
import unittest

from check_vector_prefix_bytes import vectors, verify


def catalog():
    forms = []
    for _, marker, name, packed, memory, _, vl, _, w in vectors():
        pp = {"VADDPS": 0, "VADDPD": 1, "VADDSS": 2, "VADDSD": 3}.get(name, 1)
        if marker == "EVV":
            w = int(name in ("VADDPD", "VADDSD"))
        forms.append({"id": f"synthetic:{len(forms)}", "iclass": name, "patterns": [{
            "tokens": [marker, ("VL128", "VL256", "VL512")[vl]],
            "modrm_domains": {"MOD": [0 if memory else 3]},
            "encoded_pp": pp, "explicit_xed_w": w, "explicit_xed_vl": vl if packed else None,
        }]})
    return forms


class VectorSelectorTypes(unittest.TestCase):
    def test_exact_integer_and_null_selectors(self):
        with contextlib.redirect_stdout(io.StringIO()) as output:
            verify(catalog())
        self.assertEqual(len(output.getvalue().splitlines()), len(list(vectors())))

    def test_equal_but_noninteger_selectors_are_rejected(self):
        for field in ("encoded_pp", "explicit_xed_w", "explicit_xed_vl"):
            for value in (0, 1, 2, 3):
                for substitute in (float(value), bool(value)) if value < 2 else (float(value),):
                    forms = catalog()
                    matching = [p for form in forms for p in form["patterns"]
                                if type(p[field]) is int and p[field] == value]
                    if not matching:
                        continue
                    with self.subTest(field=field, value=value, substitute=type(substitute).__name__):
                        matching[0][field] = substitute
                        with contextlib.redirect_stdout(io.StringIO()), self.assertRaisesRegex(ValueError, "catalog selectors disagree"):
                            verify(forms)


if __name__ == "__main__":
    unittest.main()
