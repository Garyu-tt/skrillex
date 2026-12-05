# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import sys
import unittest
from tempfile import TemporaryDirectory
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.isa.gaps import build_gap_matrix
from tools.isa.coverage import _validate_evidence
from tools.isa.xed_model import XedFormatError, load_json, require_source_lock


class GapMatrixTests(unittest.TestCase):
    def setUp(self):
        self.source = {"name": "intel-xed", "revision": "fixture"}
        self.catalog = {"schema_version": 1, "architecture": "x86",
                        "catalog_state": "catalogued", "scope": "all", "source": self.source,
                        "forms": [
                            {"id": "b", "state": "catalogued", "iclass": "ADD",
                             "extension": "BASE", "category": "BINARY", "patterns": ["b"]},
                            {"id": "a", "state": "catalogued", "iclass": "ADD",
                             "extension": "BASE", "category": "BINARY", "patterns": ["a"]},
                            {"id": "c", "state": "catalogued", "iclass": "VADDPS",
                             "extension": "AVX", "category": "SIMD"}]}
        missing = {"state": "missing", "evidence": []}
        partial = {"state": "partial", "evidence": ["code:tools/isa/gaps.py"]}
        excluded = {"state": "unsupported_by_design", "evidence": [], "rationale": "fixture"}
        self.support = {"schema_version": 1, "architecture": "x86", "catalog_source": self.source,
                        "forms": {"a": {"decode": partial, "semantics": missing,
                                        "translation": excluded, "verification": missing}}}

    def test_keeps_unclaimed_forms_and_exact_stage_states(self):
        report = build_gap_matrix(self.catalog, self.support, ROOT)
        rows = {row["id"]: row for row in report["forms"]}
        self.assertEqual(set(rows), {"a", "b", "c"})
        self.assertEqual(rows["a"]["stages"]["decode"]["state"], "partial")
        self.assertEqual(rows["b"]["stages"]["decode"]["state"], "missing")
        self.assertEqual(rows["a"]["patterns"], ["a"])
        self.assertEqual(rows["a"]["excluded_stages"], ["translation"])
        self.assertNotIn("translation", rows["a"]["work_stages"])
        self.assertIn("translation", rows["b"]["work_stages"])
        self.assertEqual(report["stage_counts"]["decode"]["missing"], 2)
        self.assertEqual(report["stage_counts"]["decode"]["partial"], 1)
        self.assertEqual(report["stage_counts"]["decode"]["verified"], 0)
        self.assertEqual(sum(g["entries"] for g in report["families"]), 3)

    def test_cli_rejects_output_aliasing_either_input(self):
        import contextlib
        import io
        import json
        import os
        from tools.isa.gaps import main

        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, support = root / "catalog.json", root / "support.json"
            catalog_bytes = json.dumps(self.catalog).encode("utf-8")
            support_bytes = json.dumps(self.support).encode("utf-8")
            catalog.write_bytes(catalog_bytes)
            support.write_bytes(support_bytes)

            def invoke(output):
                with contextlib.redirect_stdout(io.StringIO()) as stdout, \
                        contextlib.redirect_stderr(io.StringIO()) as stderr:
                    status = main(["--catalog", str(catalog), "--support", str(support),
                                   "--output", str(output), "--repo-root", str(ROOT)])
                return status, stdout.getvalue(), stderr.getvalue()

            for source in (catalog, support):
                for kind in ("direct", "relative", "hardlink", "symlink"):
                    with self.subTest(source=source.name, kind=kind):
                        output = root / ("alias-" + kind)
                        if kind == "direct":
                            output = source
                        elif kind == "relative":
                            (root / "nested").mkdir(exist_ok=True)
                            output = root / "nested" / ".." / source.name
                        else:
                            try:
                                if kind == "hardlink":
                                    os.link(source, output)
                                else:
                                    output.symlink_to(source)
                            except (OSError, NotImplementedError) as error:
                                self.skipTest("link creation unavailable: " + str(error))
                        try:
                            status, stdout, stderr = invoke(output)
                            self.assertEqual(status, 2, stderr)
                            self.assertEqual(stdout, "")
                            self.assertIn("output aliases an input", stderr)
                            self.assertEqual(catalog.read_bytes(), catalog_bytes)
                            self.assertEqual(support.read_bytes(), support_bytes)
                        finally:
                            if kind in ("hardlink", "symlink"):
                                output.unlink()
            output = root / "generated" / "matrix.json"
            for _ in range(2):
                status, stdout, stderr = invoke(output)
                self.assertEqual(status, 0, stderr)
                self.assertEqual(json.loads(output.read_text(encoding="utf-8")),
                                 build_gap_matrix(self.catalog, self.support, ROOT))
                self.assertEqual(catalog.read_bytes(), catalog_bytes)
                self.assertEqual(support.read_bytes(), support_bytes)

    def test_publication_preserves_existing_output_on_write_and_replace_failures(self):
        import json
        from tempfile import NamedTemporaryFile
        from tools.isa.gaps import _publish_report

        report = {"count": 2, "forms": ["ADD", "SUB"]}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            output = root / "matrix.json"
            _publish_report(output, report)
            self.assertEqual(json.loads(output.read_text(encoding="utf-8")), report)
            report["count"] = 3
            _publish_report(output, report)
            self.assertEqual(json.loads(output.read_text(encoding="utf-8")), report)
            original = output.read_bytes()

            def fail_write(*args, **kwargs):
                temporary = NamedTemporaryFile(*args, **kwargs)
                write = temporary.write

                def partial_write(payload):
                    write(payload[:10])
                    raise OSError("injected write failure")

                temporary.write = partial_write
                return temporary

            for target in (output, root / "missing.json"):
                for fault in ("write", "replace"):
                    with self.subTest(target=target.name, fault=fault):
                        context = (patch("tools.isa.gaps.NamedTemporaryFile", side_effect=fail_write)
                                   if fault == "write" else
                                   patch.object(Path, "replace", side_effect=OSError("injected rename failure")))
                        with context, self.assertRaisesRegex(OSError, "injected"):
                            _publish_report(target, {"new": True})
                        self.assertEqual(output.read_bytes(), original)
                        self.assertEqual(list(root.iterdir()), [output])

    def test_publication_refuses_nonregular_destinations(self):
        import os
        from tools.isa.gaps import _publish_report

        with TemporaryDirectory() as directory:
            root = Path(directory)
            target = root / "protected.json"
            target.write_bytes(b"original")
            folder = root / "folder"
            folder.mkdir()
            with self.assertRaisesRegex(XedFormatError, "regular file"):
                _publish_report(folder, {})
            self.assertTrue(folder.is_dir())
            if hasattr(os, "mkfifo"):
                fifo = root / "pipe"
                os.mkfifo(fifo)
                with self.assertRaisesRegex(XedFormatError, "regular file"):
                    _publish_report(fifo, {})
                self.assertTrue(fifo.is_fifo())
            link = root / "link"
            try:
                link.symlink_to(target)
            except (OSError, NotImplementedError):
                pass
            else:
                with self.assertRaisesRegex(XedFormatError, "regular file"):
                    _publish_report(link, {})
                self.assertTrue(link.is_symlink())
            self.assertEqual(target.read_bytes(), b"original")
            self.assertEqual(list(root.glob(".gap-matrix-*.tmp")), [])

    def test_deterministic_order_and_no_unknown_ids(self):
        expected = build_gap_matrix(self.catalog, self.support, ROOT)
        self.catalog["forms"].reverse()
        self.assertEqual(expected, build_gap_matrix(self.catalog, self.support, ROOT))
        self.support["forms"]["unknown"] = {}
        with self.assertRaisesRegex(XedFormatError, "unknown form IDs"):
            build_gap_matrix(self.catalog, self.support, ROOT)

    def test_empty_evidence_details_do_not_count_as_support(self):
        for kind in ("hardware", "command", "external", "test", "code"):
            for suffix in ("", " \t"):
                with self.subTest(kind=kind, suffix=suffix):
                    self.support["forms"]["a"]["decode"] = {
                        "state": "verified", "evidence": [kind + ":" + suffix]
                    }
                    with self.assertRaisesRegex(XedFormatError, "evidence detail must be non-empty"):
                        build_gap_matrix(self.catalog, self.support, ROOT)

    def test_nonempty_evidence_details_are_preserved(self):
        for evidence in ("hardware:synthetic fixture", "command:make test",
                         "external:synthetic reference", "test:tests/isa/test_gap_matrix.py",
                         "code:tools/isa/gaps.py"):
            with self.subTest(evidence=evidence):
                self.support["forms"]["a"]["decode"] = {
                    "state": "partial", "evidence": [evidence]
                }
                report = build_gap_matrix(self.catalog, self.support, ROOT)
                row = next(row for row in report["forms"] if row["id"] == "a")
                self.assertEqual(row["stages"]["decode"]["evidence"], [evidence])


    def test_catalog_and_overlay_require_nonblank_source_provenance(self):
        for key in ("name", "revision"):
            for invalid in (None, "", " \t", 123, True, [], {}):
                for target in ("both", "catalog", "support"):
                    with self.subTest(key=key, invalid=invalid, target=target):
                        catalog = {**self.catalog, "source": dict(self.source)}
                        support = {**self.support, "catalog_source": dict(self.source)}
                        for name, source in (("catalog", catalog["source"]),
                                             ("support", support["catalog_source"])):
                            if target in (name, "both"):
                                source[key] = invalid
                        with self.assertRaisesRegex(XedFormatError, "must be non-empty text"):
                            build_gap_matrix(catalog, support, ROOT)
            catalog = {**self.catalog, "source": dict(self.source)}
            support = {**self.support, "catalog_source": dict(self.source)}
            self.assertEqual(build_gap_matrix(catalog, support, ROOT)["entry_count"], 3)
            support["catalog_source"][key] = "different"
            with self.assertRaisesRegex(XedFormatError, "does not match catalog"):
                build_gap_matrix(catalog, support, ROOT)
            for source in (catalog["source"], support["catalog_source"]):
                del source[key]
            with self.assertRaisesRegex(XedFormatError, "must be non-empty text"):
                build_gap_matrix(catalog, support, ROOT)

    def test_blank_catalog_form_ids_are_rejected_even_if_unclaimed(self):
        for invalid in ("", " ", "\t\n", "\u2003"):
            with self.subTest(invalid=invalid):
                forms = [dict(form) for form in self.catalog["forms"]]
                forms[0]["id"] = invalid
                catalog = {**self.catalog, "forms": forms}
                with self.assertRaisesRegex(XedFormatError, "invalid or duplicate form ID"):
                    build_gap_matrix(catalog, self.support, ROOT)
        self.assertEqual(build_gap_matrix(self.catalog, self.support, ROOT)["entry_count"], 3)

    def test_schema_version_must_be_integer_one(self):
        for invalid in (True, False, 1.0, 0, 2, "1", None, [], {}):
            for target in ("catalog", "support", "both"):
                with self.subTest(invalid=invalid, target=target):
                    catalog = dict(self.catalog)
                    support = dict(self.support)
                    if target in ("catalog", "both"):
                        catalog["schema_version"] = invalid
                    if target in ("support", "both"):
                        support["schema_version"] = invalid
                    with self.assertRaisesRegex(XedFormatError, "schema version 1"):
                        build_gap_matrix(catalog, support, ROOT)
        for target in ("catalog", "support"):
            with self.subTest(absent=target):
                catalog = dict(self.catalog)
                support = dict(self.support)
                del (catalog if target == "catalog" else support)["schema_version"]
                with self.assertRaisesRegex(XedFormatError, "schema version 1"):
                    build_gap_matrix(catalog, support, ROOT)
        self.assertEqual(build_gap_matrix(self.catalog, self.support, ROOT)["entry_count"], 3)


    def test_nonobject_inputs(self):
        import contextlib
        import io
        import json
        from tools.isa.gaps import main

        source = {"name": "intel-xed", "revision": "fixture"}
        valid_catalog = {"schema_version": 1, "architecture": "x86",
                         "catalog_state": "catalogued", "scope": "all", "source": source,
                         "forms": [{"id": "a", "iclass": "ADD", "state": "catalogued"}]}
        valid_support = {"schema_version": 1, "architecture": "x86",
                         "catalog_source": source, "forms": {}}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog_path, support_path, output = (root / name for name in ("catalog.json", "support.json", "out.json"))
            for invalid in (None, [], [1], "text", 0, 1.5, True, False):
                for where in ("catalog", "support overlay"):
                    with self.subTest(where=where, invalid=invalid):
                        catalog = invalid if where == "catalog" else valid_catalog
                        support = invalid if where == "support overlay" else valid_support
                        with self.assertRaisesRegex(XedFormatError, where + " must be a JSON object"):
                            build_gap_matrix(catalog, support, root)
                        catalog_path.write_text(json.dumps(catalog), encoding="utf-8")
                        support_path.write_text(json.dumps(support), encoding="utf-8")
                        output.write_bytes(b"old report")
                        with contextlib.redirect_stdout(io.StringIO()) as stdout, contextlib.redirect_stderr(io.StringIO()) as stderr:
                            status = main(["--catalog", str(catalog_path), "--support", str(support_path), "--output", str(output)])
                        self.assertEqual(status, 2)
                        self.assertEqual(stdout.getvalue(), "")
                        self.assertEqual(stderr.getvalue(), "error: " + where + " must be a JSON object\n")
                        self.assertEqual(output.read_bytes(), b"old report")
                        self.assertEqual(json.loads(catalog_path.read_text()), catalog)
                        self.assertEqual(json.loads(support_path.read_text()), support)
            self.assertEqual(build_gap_matrix(valid_catalog, valid_support, root)["entry_count"], 1)


class JsonInputTests(unittest.TestCase):
    def test_duplicate_keys_are_rejected_at_every_object_depth(self):
        with TemporaryDirectory() as directory:
            path = Path(directory) / "input.json"
            for raw in ('{"forms": {}, "forms": {}}',
                        '{"forms": {"a": {"state": "missing", "state": "verified"}}}',
                        r'{"id": 1, "\u0069d": 2}'):
                with self.subTest(raw=raw):
                    path.write_text(raw, encoding="utf-8")
                    with self.assertRaisesRegex(XedFormatError, "duplicate JSON key") as caught:
                        load_json(path)
                    self.assertIn(str(path), str(caught.exception))
            path.write_text('{"a": {"id": 1}, "b": {"id": 2}}', encoding="utf-8")
            self.assertEqual(load_json(path), {"a": {"id": 1}, "b": {"id": 2}})
            path.write_text("{", encoding="utf-8")
            with self.assertRaisesRegex(XedFormatError, "invalid JSON"):
                load_json(path)

    def test_non_json_constants_are_rejected(self):
        with TemporaryDirectory() as directory:
            path = Path(directory) / "input.json"
            for token in ("NaN", "Infinity", "-Infinity"):
                for raw in (token, '{"meta": [' + token + ']}'):
                    with self.subTest(raw=raw):
                        path.write_text(raw, encoding="utf-8")
                        with self.assertRaisesRegex(XedFormatError, "invalid JSON constant") as caught:
                            load_json(path)
                        self.assertIn(str(path), str(caught.exception))
                        self.assertIn(token, str(caught.exception))
            path.write_text('{"labels": ["NaN", "Infinity", "-Infinity"], "number": 1.5}', encoding="utf-8")
            self.assertEqual(load_json(path), {"labels": ["NaN", "Infinity", "-Infinity"], "number": 1.5})


    def test_invalid_utf8_is_a_domain_error(self):
        with TemporaryDirectory() as directory:
            path = Path(directory) / "input.json"
            for raw in (b'"\xff"', b'"\xc0\xaf"', b'"\xed\xa0\x80"', b'"\xe2\x82'):
                with self.subTest(raw=raw):
                    path.write_bytes(raw)
                    with self.assertRaisesRegex(XedFormatError, "invalid UTF-8") as caught:
                        load_json(path)
                    self.assertIn(str(path), str(caught.exception))
                    self.assertIsInstance(caught.exception.__cause__, UnicodeDecodeError)
            path.write_text('{"label": "é漢"}', encoding="utf-8")
            self.assertEqual(load_json(path), {"label": "é漢"})

    def test_excessive_json_nesting_is_a_domain_error(self):
        with TemporaryDirectory() as directory:
            path = Path(directory) / "input.json"
            depth = 20000
            for opening, closing in (("[", "]"), ('{"nested":', "}")):
                with self.subTest(opening=opening):
                    path.write_text(opening * depth + "0" + closing * depth, encoding="utf-8")
                    with self.assertRaisesRegex(XedFormatError, "JSON nesting exceeds parser limit") as caught:
                        load_json(path)
                    self.assertIn(str(path), str(caught.exception))
                    self.assertIsInstance(caught.exception.__cause__, RecursionError)
            path.write_text('{"nested": [{"id": 1}]}', encoding="utf-8")
            self.assertEqual(load_json(path), {"nested": [{"id": 1}]})


    @unittest.skipUnless(hasattr(sys, "set_int_max_str_digits"), "integer conversion limit unavailable")
    def test_excessive_json_integer_is_a_domain_error(self):
        previous = sys.get_int_max_str_digits()
        self.addCleanup(sys.set_int_max_str_digits, previous)
        sys.set_int_max_str_digits(640)
        with TemporaryDirectory() as directory:
            path = Path(directory) / "input.json"
            digits = "9" * 641
            for raw in (digits, "-" + digits, '{"nested": [' + digits + ']}'):
                with self.subTest(raw=raw[:20]):
                    path.write_text(raw, encoding="utf-8")
                    with self.assertRaisesRegex(XedFormatError, "JSON integer exceeds parser limit") as caught:
                        load_json(path)
                    self.assertIn(str(path), str(caught.exception))
                    self.assertIs(type(caught.exception.__cause__), ValueError)
            path.write_text(digits[:-1], encoding="utf-8")
            self.assertEqual(load_json(path), int(digits[:-1]))
            path.write_text('"' + digits + '"', encoding="utf-8")
            self.assertEqual(load_json(path), digits)
            path.write_text('{"a": 1, "a": 2}', encoding="utf-8")
            with self.assertRaisesRegex(XedFormatError, "duplicate JSON key"):
                load_json(path)


    def test_json_float_overflow_is_a_domain_error(self):
        with TemporaryDirectory() as directory:
            path = Path(directory) / "input.json"
            for raw in ("1e999", "-1E999", '{"nested": [1.8e308]}'):
                with self.subTest(raw=raw):
                    path.write_text(raw, encoding="utf-8")
                    with self.assertRaisesRegex(XedFormatError, "JSON number exceeds finite float range") as caught:
                        load_json(path)
                    self.assertIn(str(path), str(caught.exception))
            path.write_text('[1.7976931348623157e308, -1.25e-2, 0.0, "1e999"]', encoding="utf-8")
            self.assertEqual(load_json(path), [1.7976931348623157e308, -0.0125, 0.0, "1e999"])
            path.write_text('NaN', encoding="utf-8")
            with self.assertRaisesRegex(XedFormatError, "invalid JSON constant"):
                load_json(path)

    def test_source_lock_scope_rejects_every_wrong_json_type(self):
        path = Path("lock.json")
        source = {"name": "intel-xed", "url": "https://example.invalid/xed",
                  "revision": "a" * 40, "license": "Apache-2.0"}
        for invalid in (None, True, 1, 1.0, "", " base", "ALL", [], {}, ["base"], {"scope": "all"}):
            with self.subTest(invalid=invalid):
                with self.assertRaisesRegex(XedFormatError, r"lock\.json: default_scope must be base or all"):
                    require_source_lock(dict(source, default_scope=invalid), path)
        for valid in ("base", "all"):
            lock = dict(source, default_scope=valid)
            self.assertEqual(require_source_lock(lock, path), lock)


class EvidencePathTests(unittest.TestCase):
    def test_resolution_errors_are_domain_errors(self):
        for error in (RuntimeError("Symlink loop"), OSError("I/O failure"), ValueError("bad path")):
            with self.subTest(error=type(error).__name__), patch.object(Path, "resolve", side_effect=error):
                with self.assertRaisesRegex(XedFormatError, "invalid evidence path"):
                    _validate_evidence(["test:synthetic.py"], "a.decode", Path("."))

    def test_stat_errors_are_domain_errors(self):
        with TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            with patch.object(Path, "is_file", side_effect=OSError("I/O failure")):
                with self.assertRaisesRegex(XedFormatError, "invalid evidence path"):
                    _validate_evidence(["code:synthetic.py"], "a.decode", root)

    def test_real_invalid_and_valid_paths(self):
        with TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            (root / "valid.py").write_text("pass\n", encoding="utf-8")
            self.assertEqual(_validate_evidence(["test:valid.py::case"], "a.decode", root),
                             ["test:valid.py::case"])
            with self.assertRaisesRegex(XedFormatError, "evidence path"):
                _validate_evidence(["test:bad\0path"], "a.decode", root)
            try:
                (root / "cycle").symlink_to("cycle")
            except (OSError, NotImplementedError):
                self.skipTest("symlinks unavailable")
            with self.assertRaisesRegex(XedFormatError, "evidence path"):
                _validate_evidence(["test:cycle"], "a.decode", root)


if __name__ == "__main__":
    unittest.main()
