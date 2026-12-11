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
        tokens = [marker, ("VL128", "VL256", "VL512")[vl], ("VNP", "V66", "VF3", "VF2")[pp[name]]]
        if w is not None:
            tokens.append(f"W{w}")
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


    def test_selector_numbers_require_integer_types(self):
        from copy import deepcopy
        import json

        forms = synthetic_forms()
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        for i, row in enumerate(forms):
            original = row["patterns"][0]
            for field in ("explicit_xed_w", "encoded_pp", "explicit_xed_vl"):
                value = original[field]
                if value is None:
                    continue
                mutants = [float(value)] + ([bool(value)] if value in (0, 1) else [])
                for mutant in mutants:
                    with self.subTest(form=row["id"], field=field, mutant=repr(mutant)):
                        changed = deepcopy(forms)
                        changed[i]["patterns"][0][field] = mutant
                        bad = StringIO()
                        with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "invalid selector type"):
                            verify(json.loads(json.dumps(changed)))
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


    def test_form_ids_are_unique_evidence_tokens(self):
        from copy import deepcopy

        forms = synthetic_forms()
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        for i in range(len(forms)):
            for identity in (None, False, 1, [], {}, "", "two words", "bad\nPASS",
                             "\x1b[2J", "\ud800", "é", "x" * 129):
                with self.subTest(index=i, identity=repr(identity)):
                    changed = deepcopy(forms)
                    changed[i]["id"] = identity
                    bad = StringIO()
                    with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "invalid catalog form ID"):
                        verify(changed)
                    self.assertEqual(bad.getvalue(), "")
            changed = deepcopy(forms)
            changed[i]["id"] = forms[(i + 1) % len(forms)]["id"]
            bad = StringIO()
            with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "duplicate catalog form ID"):
                verify(changed)
            self.assertEqual(bad.getvalue(), "")
        # Even an unselected form may not share the identity of a selected form.
        unselected = {"iclass": "OTHER", "patterns": [], "id": forms[0]["id"]}
        bad = StringIO()
        with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "duplicate catalog form ID"):
            verify(forms + [unselected])
        self.assertEqual(bad.getvalue(), "")
        actual_style = deepcopy(forms)
        for i, form in enumerate(actual_style):
            form["id"] = f"xed:{i:024x}"
        actual = StringIO()
        with redirect_stdout(actual):
            verify(actual_style)
        self.assertEqual(len(actual.getvalue().splitlines()), len(list(vectors())))
        retry = StringIO()
        with redirect_stdout(retry):
            verify(forms)
        self.assertEqual(retry.getvalue(), good.getvalue())


    def test_modrm_domains_require_integer_lists(self):
        from copy import deepcopy
        import json

        forms = synthetic_forms()
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        # Last case uses raw MOD=REG=RM=0. Mutate each domain independently;
        # keep a matching integer for the mixed-list cases to catch silent filtering.
        for field, limit in (("MOD", 3), ("REG", 7), ("RM", 7)):
            for mutant in ([False], [0.0], [0, False], [0, 0.0], [0, -1],
                           [0, limit + 1], [0, "0"], {"0": True}, "0", None):
                with self.subTest(field=field, mutant=repr(mutant)):
                    changed = deepcopy(forms)
                    changed[-1]["patterns"][0]["modrm_domains"][field] = mutant
                    bad = StringIO()
                    with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "invalid ModRM domain"):
                        verify(json.loads(json.dumps(changed)))
                    self.assertEqual(bad.getvalue(), "")
        for field in ("MOD", "REG", "RM"):
            changed = deepcopy(forms)
            del changed[-1]["patterns"][0]["modrm_domains"][field]
            bad = StringIO()
            with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "invalid ModRM domain"):
                verify(changed)
            self.assertEqual(bad.getvalue(), "")
        restricted = deepcopy(forms)
        restricted[-1]["patterns"][0]["modrm_domains"] = {"MOD": [0], "REG": [0], "RM": [0]}
        for control in (restricted, forms):
            out = StringIO()
            with redirect_stdout(out):
                verify(control)
            self.assertEqual(out.getvalue(), good.getvalue())

    def test_external_tool_stdout_never_becomes_evidence(self):
        import json
        import os
        from pathlib import Path
        import shlex
        import subprocess
        import sys
        import tempfile

        if os.name != "posix":
            self.skipTest("POSIX tool wrappers required")
        checker = Path(__file__).with_name("check_vector_prefix_bytes.py")
        forms = synthetic_forms()
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            catalog = root / "catalog.json"
            catalog.write_text(json.dumps({"forms": forms}), encoding="utf-8")
            command = [sys.executable, str(checker), str(catalog)]
            good = subprocess.run(command, capture_output=True, check=True)
            self.assertEqual(len(good.stdout.splitlines()), len(list(vectors())))
            for tool in ("as", "objcopy"):
                wrapper = root / tool
                real = shlex.quote(str(Path(shutil.which(tool)).absolute()))
                wrapper.write_text(
                    "#!/bin/sh\n"
                    f"printf '%s\\n' 'unexpected {tool} stdout'\n"
                    f"printf '%s\\n' 'diagnostic {tool}' >&2\n"
                    f'if [ "$SKRILLEX_TEST_FAIL_TOOL" = "{tool}" ]; then exit 7; fi\n'
                    f'exec {real} "$@"\n', encoding="utf-8")
                wrapper.chmod(0o700)
            env = dict(os.environ, PATH=str(root) + os.pathsep + os.environ.get("PATH", ""))

            def run(fail=""):
                return subprocess.run(command, capture_output=True,
                                      env=dict(env, SKRILLEX_TEST_FAIL_TOOL=fail))

            for tool in ("as", "objcopy"):
                with self.subTest(tool=tool):
                    failed = run(tool)
                    self.assertNotEqual(failed.returncode, 0)
                    self.assertEqual(failed.stdout, b"")
                    self.assertIn(f"diagnostic {tool}".encode(), failed.stderr)
            noisy = run()
            self.assertEqual(noisy.returncode, 0, noisy.stderr)
            self.assertEqual(noisy.stdout, good.stdout)
            catalog.write_text(json.dumps({"forms": forms[:-1]}), encoding="utf-8")
            late = run()
            self.assertNotEqual(late.returncode, 0)
            self.assertEqual(late.stdout, b"")
            self.assertIn(b"catalog selectors disagree", late.stderr)
            catalog.write_text(json.dumps({"forms": forms}), encoding="utf-8")
            retry = run()
            self.assertEqual(retry.returncode, 0, retry.stderr)
            self.assertEqual(retry.stdout, good.stdout)

    def test_duplicate_json_keys_never_become_evidence(self):
        import json
        import subprocess
        import sys
        import tempfile
        from pathlib import Path

        checker = Path(__file__).with_name("check_vector_prefix_bytes.py")
        clean = json.dumps({"forms": synthetic_forms()}, separators=(",", ":"))
        mutants = [
            clean.replace('"forms":', '"forms":[],"forms":', 1),
            clean.replace('"id":"0"', '"id":"bad id","id":"0"', 1),
            clean.replace('"encoded_pp":0', '"encoded_pp":false,"encoded_pp":0', 1),
            clean.replace('"MOD":[3]', '"MOD":[false],"MOD":[3]', 1),
            clean.replace('"id":"0"', r'"\u0069d":"bad id","id":"0"', 1),
            clean[:-1] + ',"unused":{"k":1,"k":2}}',
        ]
        with tempfile.TemporaryDirectory() as directory:
            catalog = Path(directory) / "catalog.json"
            command = [sys.executable, str(checker), str(catalog)]

            def run(raw):
                catalog.write_text(raw, encoding="utf-8")
                return subprocess.run(command, capture_output=True)

            good = run(clean)
            self.assertEqual(good.returncode, 0, good.stderr)
            self.assertEqual(len(good.stdout.splitlines()), len(list(vectors())))
            for i, mutant in enumerate(mutants):
                with self.subTest(case=i):
                    self.assertNotEqual(mutant, clean)
                    bad = run(mutant)
                    self.assertNotEqual(bad.returncode, 0)
                    self.assertEqual(bad.stdout, b"")
                    self.assertIn(b"duplicate catalog JSON key", bad.stderr)
                    retry = run(clean)
                    self.assertEqual(retry.returncode, 0, retry.stderr)
                    self.assertEqual(retry.stdout, good.stdout)



    def test_nonstandard_json_constants_never_become_evidence(self):
        import json
        import subprocess
        import sys
        import tempfile
        from pathlib import Path

        checker = Path(__file__).with_name("check_vector_prefix_bytes.py")
        clean = json.dumps({"forms": synthetic_forms()}, separators=(",", ":"))
        with tempfile.TemporaryDirectory() as directory:
            catalog = Path(directory) / "catalog.json"
            command = [sys.executable, str(checker), str(catalog)]

            def run(raw):
                catalog.write_text(raw, encoding="utf-8")
                return subprocess.run(command, capture_output=True)

            good = run(clean)
            self.assertEqual(good.returncode, 0, good.stderr)
            self.assertEqual(len(good.stdout.splitlines()), len(list(vectors())))
            for token in ("NaN", "Infinity", "-Infinity"):
                mutants = (
                    clean[:-1] + ',"unused":' + token + '}',
                    clean[:-1] + ',"unused":{"nested":[' + token + ']}}',
                    clean.replace('"tokens":', '"unused":' + token + ',"tokens":', 1),
                )
                for i, raw in enumerate(mutants):
                    with self.subTest(token=token, location=i):
                        self.assertNotEqual(raw, clean)
                        bad = run(raw)
                        self.assertNotEqual(bad.returncode, 0)
                        self.assertEqual(bad.stdout, b"")
                        self.assertIn(b"nonstandard catalog JSON constant", bad.stderr)
                quoted = run(clean[:-1] + ',"unused":' + json.dumps(token) + '}')
                self.assertEqual(quoted.returncode, 0, quoted.stderr)
                self.assertEqual(quoted.stdout, good.stdout)
            finite = run(clean[:-1] + ',"unused":[0,-1,1.25,1e4,null,true,false]}')
            self.assertEqual(finite.returncode, 0, finite.stderr)
            self.assertEqual(finite.stdout, good.stdout)
            retry = run(clean)
            self.assertEqual(retry.returncode, 0, retry.stderr)
            self.assertEqual(retry.stdout, good.stdout)


    def test_catalog_requires_utf8_without_bom(self):
        import json
        import subprocess
        import sys
        import tempfile
        from pathlib import Path

        checker = Path(__file__).with_name("check_vector_prefix_bytes.py")
        clean = json.dumps({"forms": synthetic_forms(), "metadata": "é€😀"}, ensure_ascii=False)
        valid = clean.encode("utf-8")
        mutants = [(encoding, clean.encode(encoding)) for encoding in (
            "utf-8-sig", "utf-16", "utf-16-le", "utf-16-be", "utf-32", "utf-32-le", "utf-32-be")]
        mutants.extend(("malformed UTF-8", valid.replace("é".encode("utf-8"), bad, 1))
                       for bad in (b"\xc0\xaf", b"\xed\xa0\x80", b"\xf4\x90\x80\x80", b"\xe2\x82"))
        with tempfile.TemporaryDirectory() as directory:
            catalog = Path(directory) / "catalog.json"
            command = [sys.executable, str(checker), str(catalog)]

            def run(raw):
                catalog.write_bytes(raw)
                return subprocess.run(command, capture_output=True, timeout=10)

            good = run(valid)
            self.assertEqual(good.returncode, 0, good.stderr)
            self.assertEqual(len(good.stdout.splitlines()), len(list(vectors())))
            for index, (label, raw) in enumerate(mutants):
                with self.subTest(case=index, encoding=label):
                    self.assertNotEqual(raw, valid)
                    bad = run(raw)
                    self.assertNotEqual(bad.returncode, 0)
                    self.assertEqual(bad.stdout, b"")
                    retry = run(valid)
                    self.assertEqual(retry.returncode, 0, retry.stderr)
                    self.assertEqual(retry.stdout, good.stdout)


    def test_catalog_float_overflow_never_becomes_evidence(self):
        import json
        import subprocess
        import sys
        import tempfile
        from pathlib import Path

        checker = Path(__file__).with_name("check_vector_prefix_bytes.py")
        clean = json.dumps({"forms": synthetic_forms()}, separators=(",", ":"))
        with tempfile.TemporaryDirectory() as directory:
            catalog = Path(directory) / "catalog.json"
            command = [sys.executable, str(checker), str(catalog)]

            def run(raw):
                catalog.write_text(raw, encoding="utf-8")
                return subprocess.run(command, capture_output=True, timeout=10)

            good = run(clean)
            self.assertEqual(good.returncode, 0, good.stderr)
            self.assertEqual(len(good.stdout.splitlines()), len(list(vectors())))
            for token in ("1e309", "-1e309", "1.8e308", "-1.8e308", "1e999999"):
                mutants = (
                    clean[:-1] + ',"unused":' + token + '}',
                    clean[:-1] + ',"unused":{"nested":[' + token + ']}}',
                    clean.replace('"tokens":', '"unused":' + token + ',"tokens":', 1),
                )
                for index, raw in enumerate(mutants):
                    with self.subTest(token=token, location=index):
                        self.assertNotEqual(raw, clean)
                        bad = run(raw)
                        self.assertNotEqual(bad.returncode, 0)
                        self.assertEqual(bad.stdout, b"")
                        self.assertIn(b"nonfinite catalog JSON number", bad.stderr)
                        retry = run(clean)
                        self.assertEqual(retry.returncode, 0, retry.stderr)
                        self.assertEqual(retry.stdout, good.stdout)
            finite = run(clean[:-1] + ',"unused":[0.0,-0.0,1.25,1e4,'
                         '1.7976931348623157e308,-1.7976931348623157e308,'
                         '5e-324,1e-999,"1e309",123]}')
            self.assertEqual(finite.returncode, 0, finite.stderr)
            self.assertEqual(finite.stdout, good.stdout)



    def test_pattern_tokens_require_split_string_lists(self):
        from copy import deepcopy
        import json

        forms = synthetic_forms()
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        tokens = forms[-1]["patterns"][0]["tokens"]
        mutants = [" ".join(tokens), {t: True for t in tokens}, None, 0,
                   tokens + [None], tokens + [False], tokens + [1],
                   tokens + [[]], tokens + [{}], tokens + [""],
                   tokens + ["two tokens"], tokens + ["\t"], tokens + ["\u00a0"]]
        for mutant in mutants:
            with self.subTest(mutant=repr(mutant)):
                changed = deepcopy(forms)
                changed[-1]["patterns"][0]["tokens"] = mutant
                bad = StringIO()
                with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "invalid catalog pattern tokens"):
                    verify(json.loads(json.dumps(changed)))
                self.assertEqual(bad.getvalue(), "")
        changed = deepcopy(forms)
        del changed[-1]["patterns"][0]["tokens"]
        bad = StringIO()
        with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "invalid catalog pattern tokens"):
            verify(changed)
        self.assertEqual(bad.getvalue(), "")
        # The importer uses raw.split(): irrelevant empty lists are allowed,
        # but malformed tokens in unselected forms must not be ignored.
        changed = deepcopy(forms)
        changed.append({"id": "unselected", "iclass": "OTHER", "patterns": [{"tokens": [None]}]})
        bad = StringIO()
        with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "invalid catalog pattern tokens"):
            verify(changed)
        self.assertEqual(bad.getvalue(), "")
        changed[-1]["patterns"][0]["tokens"] = []
        for control in (changed, forms):
            retry = StringIO()
            with redirect_stdout(retry):
                verify(control)
            self.assertEqual(retry.getvalue(), good.getvalue())
        self.assertEqual(len(good.getvalue().splitlines()), len(list(vectors())))


    def test_explicit_pp_alias_metadata(self):
        from copy import deepcopy

        forms = synthetic_forms()
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        aliases = ("VNP", "V66", "VF3", "VF2")
        for i, form in enumerate(forms):
            pp = form["patterns"][0]["encoded_pp"]
            right = aliases[pp]
            wrong = aliases[(pp + 1) % 4]
            for declared in ([], [wrong], [right, wrong], [right + "suffix"]):
                with self.subTest(form=form["id"], declared=declared):
                    changed = deepcopy(forms)
                    pattern = changed[i]["patterns"][0]
                    pattern["tokens"] = [t for t in pattern["tokens"] if t not in aliases] + declared
                    bad = StringIO()
                    with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "inconsistent explicit XED pp"):
                        verify(changed)
                    self.assertEqual(bad.getvalue(), "")
            control = deepcopy(forms)
            control[i]["patterns"][0]["tokens"].extend([right, wrong + "suffix"])
            out = StringIO()
            with redirect_stdout(out):
                verify(control)
            self.assertEqual(out.getvalue(), good.getvalue())
        retry = StringIO()
        with redirect_stdout(retry):
            verify(forms)
        self.assertEqual(retry.getvalue(), good.getvalue())
        self.assertEqual(len(good.getvalue().splitlines()), len(list(vectors())))



    def test_conflicting_prefix_family_tokens(self):
        from copy import deepcopy
        from unittest.mock import patch

        forms = synthetic_forms()
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        for i, form in enumerate(forms):
            tokens = form["patterns"][0]["tokens"]
            marker = "VV1" if "VV1" in tokens else "EVV"
            other = "EVV" if marker == "VV1" else "VV1"
            with self.subTest(form=form["id"]):
                changed = deepcopy(forms)
                changed[i]["patterns"][0]["tokens"].append(other)
                bad = StringIO()
                with patch("check_vector_prefix_bytes.subprocess.run") as assembler:
                    with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "conflicting vector prefix family"):
                        verify(changed)
                    assembler.assert_not_called()
                self.assertEqual(bad.getvalue(), "")
            control = deepcopy(forms)
            control[i]["patterns"][0]["tokens"].extend([marker, other + "suffix"])
            out = StringIO()
            with redirect_stdout(out):
                verify(control)
            self.assertEqual(out.getvalue(), good.getvalue())
        # Even a form not selected by the assembler cases must not carry both.
        unselected = deepcopy(forms[0])
        unselected.update(id="unselected", iclass="UNSELECTED")
        unselected["patterns"][0]["tokens"].extend(["VV1", "EVV"])
        bad = StringIO()
        with patch("check_vector_prefix_bytes.subprocess.run") as assembler:
            with redirect_stdout(bad), self.assertRaisesRegex(ValueError, "conflicting vector prefix family"):
                verify(forms + [unselected])
            assembler.assert_not_called()
        self.assertEqual(bad.getvalue(), "")
        retry = StringIO()
        with redirect_stdout(retry):
            verify(forms)
        self.assertEqual(retry.getvalue(), good.getvalue())
        self.assertEqual(len(good.getvalue().splitlines()), len(list(vectors())))


    def test_catalog_containers_fail_before_assembly(self):
        from unittest.mock import patch

        forms = synthetic_forms()
        good = StringIO()
        with redirect_stdout(good):
            verify(forms)
        mutants = [(None, "forms container"), ({}, "forms container"),
                   ("", "forms container"), (0, "forms container"),
                   (forms + [None], "form object"),
                   (forms + [[]], "form object"),
                   (forms + ["x"], "form object")]
        for value in (None, 0, [], {}, ""):
            mutants.append((forms + [{"id": "other", "iclass": value,
                                      "patterns": []}], "iclass"))
        for value in (None, 0, {}, "", False):
            mutants.append((forms + [{"id": "other", "iclass": "OTHER",
                                      "patterns": value}], "patterns container"))
        for value in (None, 0, [], "", False):
            mutants.append((forms + [{"id": "other", "iclass": "OTHER",
                                      "patterns": [value]}], "pattern object"))
        mutants.extend([
            (forms + [{"id": "other", "patterns": []}], "iclass"),
            (forms + [{"id": "other", "iclass": "OTHER"}], "patterns container"),
        ])
        for malformed, diagnostic in mutants:
            with self.subTest(diagnostic=diagnostic, malformed=repr(malformed)[-160:]):
                bad = StringIO()
                with patch("check_vector_prefix_bytes.subprocess.run") as run:
                    with redirect_stdout(bad), self.assertRaisesRegex(ValueError, diagnostic):
                        verify(malformed)
                    run.assert_not_called()
                self.assertEqual(bad.getvalue(), "")
        for control in (forms, forms + [{"id": "other", "iclass": "OTHER", "patterns": []}],
                        forms + [{"id": "other", "iclass": "OTHER",
                                  "patterns": [{"tokens": []}]}]):
            retry = StringIO()
            with redirect_stdout(retry):
                verify(control)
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
                         (15, 1, "unexpected nonzero bytes after instruction"),
                         (payload, 1, "expected pp="),
                         (1, 128, "unexpected register extension or vvvv field")]
            if prefix == 0x62:
                mutations.extend([(1, 1, "expected opcode map"),
                                  (1, 8, "invalid EVEX fixed bits"),
                                  (2, 4, "invalid EVEX fixed bits"),
                                  (2, 128, "unexpected EVEX ADD W="),
                                  (3, 16, "unexpected EVEX modifiers"),
                                  (3, 8, "unexpected register extension or vvvv field"),
                                  (3, 32, "unexpected encoded vector length")])
            else:
                mutations.append((payload, 4, "unexpected encoded vector length"))
                if prefix == 0xc4:
                    mutations.append((1, 1, "expected opcode map"))
            if w is not None:
                mutations.extend([(opcode + 2, 1, "unexpected lane immediate"),
                                  (payload, 128, "expected W=")])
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
