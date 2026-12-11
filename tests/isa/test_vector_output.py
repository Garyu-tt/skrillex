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
        if w is not None:
            tokens.append(f"W{w}")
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


    def test_nonpacked_explicit_length_metadata(self):
        from copy import deepcopy

        forms = synthetic_forms()
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        for i, row in enumerate(forms):
            if row["iclass"] in ("VADDPS", "VADDPD"):
                continue
            for mode in ("wrong", "missing", "invented", "contradictory"):
                with self.subTest(form=row["id"], mode=mode):
                    changed = deepcopy(forms)
                    pattern = changed[i]["patterns"][0]
                    if mode == "wrong":
                        pattern["explicit_xed_vl"] = 1
                    elif mode == "missing":
                        pattern["explicit_xed_vl"] = None
                    elif mode == "invented":
                        pattern["tokens"].remove("VL128")
                    else:
                        pattern["tokens"].append("VL256")
                    bad = StringIO()
                    with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "inconsistent explicit XED vector length"):
                        verify(changed)
                    self.assertEqual(bad.getvalue(), "")
            control = deepcopy(forms)
            pattern = control[i]["patterns"][0]
            pattern["tokens"].remove("VL128")
            pattern["explicit_xed_vl"] = None
            out = StringIO()
            with redirect_stdout(out):
                verify(control)
            self.assertEqual(out.getvalue(), good.getvalue())
        retry = StringIO()
        with redirect_stdout(retry):
            verify(forms)
        self.assertEqual(retry.getvalue(), good.getvalue())


    def test_explicit_w_alias_metadata(self):
        from copy import deepcopy

        forms = synthetic_forms()
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        aliases = ("norexw_prefix", "rexw_prefix")
        for i, row in enumerate(forms):
            original = row["patterns"][0]
            w = original["explicit_xed_w"]
            if w is None:
                w = int("EVV" in original["tokens"] and row["iclass"] in ("VADDPD", "VADDSD"))
            for declared in ([], [f"W{1-w}"], [f"W{w}", aliases[1-w]]):
                with self.subTest(form=row["id"], declared=declared):
                    changed = deepcopy(forms)
                    pattern = changed[i]["patterns"][0]
                    pattern["tokens"] = [t for t in pattern["tokens"] if t not in ("W0", "W1", *aliases)] + declared
                    pattern["explicit_xed_w"] = w
                    bad = StringIO()
                    with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "inconsistent explicit XED W"):
                        verify(changed)
                    self.assertEqual(bad.getvalue(), "")
            for declared in ([f"W{w}"], [aliases[w]], [f"W{w}", aliases[w]]):
                control = deepcopy(forms)
                pattern = control[i]["patterns"][0]
                pattern["tokens"] = [t for t in pattern["tokens"] if t not in ("W0", "W1", *aliases)] + declared
                pattern["explicit_xed_w"] = w
                out = StringIO()
                with redirect_stdout(out):
                    verify(control)
                self.assertEqual(out.getvalue(), good.getvalue())
        retry = StringIO()
        with redirect_stdout(retry):
            verify(forms)
        self.assertEqual(retry.getvalue(), good.getvalue())


    def test_every_fixture_refuses_corrupted_encoding_without_evidence(self):
        from pathlib import Path
        from unittest.mock import patch

        forms = synthetic_forms()
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        read_bytes = Path.read_bytes
        for index, (_, _, _, _, _, prefix, _, _, w) in enumerate(vectors()):
            opcode = {0xc5: 2, 0xc4: 3, 0x62: 4}[prefix]
            payload = 1 if prefix == 0xc5 else 2
            mutations = [(0, 1, "expected prefix"),
                         (opcode, 1, "unexpected opcode or operand"),
                         (opcode + 1, 1, "expected ModRM"),
                         (payload, 8, "unexpected register extension or vvvv field"),
                         (15, 1, "unexpected nonzero bytes after instruction")]
            if w is not None:
                mutations.append((opcode + 2, 1, "unexpected lane immediate"))
            for offset, bit, diagnostic in mutations:
                with self.subTest(case=index, offset=offset, bit=bit):
                    def corrupt(path):
                        data = bytearray(read_bytes(path))
                        data[16 * index + offset] ^= bit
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


if __name__ == "__main__":
    unittest.main()
