# SPDX-License-Identifier: GPL-3.0-or-later
from __future__ import annotations

import copy
import json
import os
import re
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch


REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.isa.coverage import render_summary, validate_support
from tools.isa.xed_model import (
    XedFormatError,
    _logical_lines,
    build_catalog,
    canonical_json_bytes,
    discover_instruction_files,
    normalize_record,
    parse_records,
)


FIXTURE = Path(__file__).parent / "fixtures" / "xed-mini.xed.txt"
REVISION = "65b44abb914477fa25fbe78f0dcc6abd4d6586f1"
SOURCE = {
    "name": "intel-xed",
    "url": "https://github.com/intelxed/xed",
    "revision": REVISION,
    "license": "Apache-2.0",
    "default_scope": "base",
}


def empty_support() -> dict[str, object]:
    return {
        "schema_version": 1,
        "architecture": "x86",
        "catalog_source": {"name": "intel-xed", "revision": REVISION},
        "forms": {},
        "notes": [],
    }


def missing_stage() -> dict[str, object]:
    return {"state": "missing", "evidence": []}


class XedParserTests(unittest.TestCase):
    def setUp(self) -> None:
        self.text = FIXTURE.read_text(encoding="utf-8")
        self.records = parse_records(self.text, "datafiles/xed-mini.xed.txt")

    def test_continuations_flags_and_operands_are_structured(self) -> None:
        self.assertEqual(len(self.records), 3)
        add = normalize_record(self.records[0], REVISION)
        assert add is not None
        self.assertEqual(add["iclass"], "ADD")
        self.assertEqual(add["iforms"], ["ADD_MEMb_IMMb_80r0"])
        self.assertEqual(add["patterns"][0]["literal_bytes"], ["0X80"])
        self.assertIn("nolock_prefix", add["patterns"][0]["prefix_rules"])
        self.assertEqual(len(add["operands"][0]["items"]), 2)
        self.assertEqual(add["operands"][0]["items"][0]["access"], "rw")
        self.assertEqual(add["flags"][0]["actions"][0], {"name": "OF", "action": "mod"})

    def test_repeated_fields_are_preserved(self) -> None:
        form = normalize_record(self.records[1], REVISION)
        assert form is not None
        self.assertEqual(len(form["patterns"]), 2)
        self.assertEqual(len(form["operands"]), 2)
        self.assertEqual(form["patterns"][1]["literal_bytes"], ["0X0F", "0X09"])

    def test_missing_iform_is_explicit(self) -> None:
        form = normalize_record(self.records[2], REVISION)
        assert form is not None
        self.assertEqual(form["iforms"], [])
        self.assertEqual(form["patterns"][0]["constraints"], ["not64"])

    def test_stable_id_ignores_path_and_line_movement(self) -> None:
        shifted = parse_records("\n\n\n" + self.text, "elsewhere/copied.xed.txt")
        original_ids = [normalize_record(record, REVISION)["id"] for record in self.records]
        shifted_ids = [normalize_record(record, REVISION)["id"] for record in shifted]
        self.assertEqual(original_ids, shifted_ids)

    def test_stable_id_uses_encoding_identity_not_classification_metadata(self) -> None:
        reclassified = self.text.replace("EXTENSION: BASE", "EXTENSION: FUTURE")
        changed = parse_records(reclassified, "datafiles/xed-mini.xed.txt")
        original_ids = [normalize_record(record, REVISION)["id"] for record in self.records]
        changed_ids = [normalize_record(record, REVISION)["id"] for record in changed]
        self.assertEqual(original_ids, changed_ids)

    def test_empty_continuation_is_not_silently_discarded(self) -> None:
        slash = "\\"
        for text, line in ((slash, 1), ("# comment\n" + slash + "\n# comment", 2),
                           ("ICLASS: ADD " + slash, 1)):
            with self.subTest(text=text):
                with self.assertRaisesRegex(XedFormatError, f"unterminated line continuation at line {line}$"):
                    list(_logical_lines(text))

    def test_empty_continuation_preserves_start_line(self) -> None:
        slash = "\\"
        for text, expected in (
            (slash + "\n# comment\nICLASS: ADD", (1, "ICLASS: ADD")),
            ("ICLASS: " + slash + "\n# comment\nADD", (1, "ICLASS: ADD")),
            ("# comment\n\nICLASS: ADD", (3, "ICLASS: ADD")),
        ):
            with self.subTest(text=text):
                self.assertEqual(list(_logical_lines(text)), [expected])

    def test_continuation_diagnostic_includes_source(self) -> None:
        slash = "\\"
        for source, text, line in (
            ("datafiles/a.txt", slash, 1),
            ("datafiles/b.txt", "# comment\n" + slash + "\n# comment", 2),
            ("datafiles/c.txt", "{\nICLASS: ADD " + slash, 2),
        ):
            with self.subTest(source=source):
                with self.assertRaises(XedFormatError) as caught:
                    parse_records(text, source)
                self.assertEqual(str(caught.exception),
                                 f"{source}: unterminated line continuation at line {line}")
        records = parse_records("{\nICLASS: " + slash + "\nADD\n}", "datafiles/ok.txt")
        self.assertEqual(records[0].fields["ICLASS"][0].value, "ADD")
        self.assertEqual(records[0].fields["ICLASS"][0].line, 2)
        with self.assertRaisesRegex(XedFormatError, "^unterminated line continuation at line 1$"):
            list(_logical_lines(slash))
        with self.assertRaisesRegex(XedFormatError, "^datafiles/other.txt:1: unterminated record$"):
            parse_records("{", "datafiles/other.txt")

    def test_unterminated_record_fails(self) -> None:
        with self.assertRaisesRegex(XedFormatError, "unterminated record"):
            parse_records("{\nICLASS: BAD\n", "bad.xed.txt")


class CatalogAndCoverageTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.xed_root = Path(self.temp.name) / "xed"
        datafiles = self.xed_root / "datafiles"
        datafiles.mkdir(parents=True)
        shutil.copyfile(FIXTURE, datafiles / "xed-mini.xed.txt")
        (datafiles / "files.cfg").write_text(
            "dec-instructions : xed-mini.xed.txt\n", encoding="utf-8"
        )
        self.catalog = build_catalog(self.xed_root, SOURCE, "base")

    def test_catalog_is_deterministic_and_compact_stats_are_exact(self) -> None:
        again = build_catalog(self.xed_root, SOURCE, "base")
        self.assertEqual(canonical_json_bytes(self.catalog), canonical_json_bytes(again))
        statistics = self.catalog["statistics"]
        self.assertEqual(statistics["catalogued_forms"], 3)
        self.assertEqual(statistics["unique_iclasses"], 3)
        self.assertEqual(statistics["forms_without_iform"], 2)
        self.assertEqual(statistics["forms_with_repeated_patterns"], 1)


    def test_empty_instruction_directive_cannot_be_ignored(self) -> None:
        config = self.xed_root / "datafiles" / "files.cfg"
        original = config.read_bytes()
        for directive in ("dec-instructions:", " dec-instructions : # comment",
                          'dec-instructions: ""', "dec-instructions: ''"):
            with self.subTest(directive=directive):
                config.write_text("dec-instructions: xed-mini.xed.txt\n" + directive + "\n",
                                  encoding="utf-8")
                with self.assertRaisesRegex(XedFormatError, "files.cfg:2: empty dec-instructions path"):
                    discover_instruction_files(self.xed_root, "base")
        config.write_bytes(original)
        self.assertEqual(discover_instruction_files(self.xed_root, "base"),
                         [(config.parent / "xed-mini.xed.txt").resolve()])

    def test_nul_instruction_directive_is_a_format_error(self) -> None:
        config = self.xed_root / "datafiles" / "files.cfg"
        original = config.read_bytes()
        for value in ("bad\x00name", "\x00", "xed-mini.xed.txt\x00"):
            with self.subTest(value=value):
                config.write_text("dec-instructions: xed-mini.xed.txt\n" +
                                  "dec-instructions: " + value + "\n", encoding="utf-8")
                with self.assertRaisesRegex(XedFormatError, "files.cfg:2: NUL in dec-instructions path"):
                    discover_instruction_files(self.xed_root, "base")
        config.write_bytes(original)
        self.assertEqual(discover_instruction_files(self.xed_root, "base"),
                         [(config.parent / "xed-mini.xed.txt").resolve()])

    def test_instruction_directive_requires_balanced_quotes(self) -> None:
        config = self.xed_root / "datafiles" / "files.cfg"
        original = config.read_bytes()
        try:
            for value in ('"xed-mini.xed.txt', "xed-mini.xed.txt'", '"xed-mini.xed.txt\''):
                with self.subTest(value=value):
                    config.write_text("dec-instructions: xed-mini.xed.txt\n" +
                                      "dec-instructions: " + value + "\n", encoding="utf-8")
                    with self.assertRaisesRegex(XedFormatError, "files.cfg:2: mismatched dec-instructions path quotes"):
                        discover_instruction_files(self.xed_root, "base")
            for value in ('xed-mini.xed.txt', '"xed-mini.xed.txt"', "'xed-mini.xed.txt'"):
                with self.subTest(value=value):
                    config.write_text("dec-instructions: " + value + " # comment\n", encoding="utf-8")
                    self.assertEqual(discover_instruction_files(self.xed_root, "base"),
                                     [(config.parent / "xed-mini.xed.txt").resolve()])
        finally:
            config.write_bytes(original)

    def test_instruction_reference_cannot_escape_xed_root(self) -> None:
        config = self.xed_root / "datafiles" / "files.cfg"
        original = config.read_bytes()
        outside = self.xed_root.parent / "outside.txt"
        outside.write_text("not pinned XED data", encoding="utf-8")
        values = ["../../outside.txt"]
        if not any(c.isspace() for c in outside.as_posix()):
            values.append(outside.as_posix())
        for value in values:
            with self.subTest(value=value):
                config.write_text(f"# comment\ndec-instructions : {value}\n", encoding="utf-8")
                with self.assertRaisesRegex(XedFormatError, "files.cfg:2: instruction file escapes XED root"):
                    discover_instruction_files(self.xed_root, "base")
        config.write_bytes(original)
        self.assertEqual(discover_instruction_files(self.xed_root, "base"),
                         [(config.parent / "xed-mini.xed.txt").resolve()])
        nested = config.parent / "extension"
        nested.mkdir()
        (nested / "files.cfg").write_text("dec-instructions : ../xed-mini.xed.txt\n", encoding="utf-8")
        self.assertEqual(discover_instruction_files(self.xed_root, "all"),
                         [(config.parent / "xed-mini.xed.txt").resolve()])

    def test_symlinked_xed_inputs_cannot_escape_root(self) -> None:
        config = self.xed_root / "datafiles" / "files.cfg"
        outside = self.xed_root.parent / "outside.txt"
        outside.write_text("dec-instructions : xed-mini.xed.txt\n", encoding="utf-8")
        link = config.parent / "linked.txt"
        try:
            link.symlink_to(outside)
        except (OSError, NotImplementedError) as error:
            self.skipTest(f"symlink unavailable: {error}")
        config.write_text("dec-instructions : linked.txt\n", encoding="utf-8")
        with self.assertRaisesRegex(XedFormatError, "instruction file escapes XED root"):
            discover_instruction_files(self.xed_root, "base")
        config.unlink()
        config.symlink_to(outside)
        with self.assertRaisesRegex(XedFormatError, "configuration escapes XED root"):
            discover_instruction_files(self.xed_root, "base")

    def test_datafiles_directory_link_cannot_escape_root(self) -> None:
        root = self.xed_root.resolve()
        datafiles = root / "datafiles"
        internal = root / "internal-data"
        outside = root.parent / "external-data"
        datafiles.rename(internal)
        outside.mkdir()
        try:
            # Both individual files resolve inside the root, but the directory
            # containing them is outside it and must never be scanned.
            for name in ("files.cfg", "xed-mini.xed.txt"):
                (outside / name).symlink_to(internal / name)
            datafiles.symlink_to(outside, target_is_directory=True)
        except (OSError, NotImplementedError) as error:
            self.skipTest(f"symlink unavailable: {error}")
        for scope in ("base", "all"):
            with self.subTest(scope=scope, location="external"):
                with patch.object(os, "walk", side_effect=AssertionError("outside scan")):
                    with self.assertRaises(XedFormatError) as caught:
                        discover_instruction_files(root, scope)
                self.assertEqual(str(caught.exception),
                                 f"{datafiles}: datafiles directory escapes XED root")
        datafiles.unlink()
        datafiles.symlink_to(internal, target_is_directory=True)
        for scope in ("base", "all"):
            with self.subTest(scope=scope, location="internal"):
                self.assertEqual(discover_instruction_files(root, scope),
                                 [internal / "xed-mini.xed.txt"])

    def test_xed_path_resolution_errors_have_source_and_cause(self) -> None:
        root = self.xed_root.resolve()
        config = root / "datafiles" / "files.cfg"
        instruction = config.parent / "xed-mini.xed.txt"
        original_resolve = Path.resolve
        for target, source in ((root, str(root)), (config.parent, str(config.parent)),
                               (config, str(config)),
                               (instruction, f"{config}:1")):
            for kind in (OSError, RuntimeError, ValueError):
                with self.subTest(target=target, kind=kind):
                    failure = kind("injected resolution failure")

                    def fail(path, *args, **kwargs):
                        if path == target:
                            raise failure
                        return original_resolve(path, *args, **kwargs)

                    with patch.object(Path, "resolve", fail):
                        with self.assertRaises(XedFormatError) as caught:
                            discover_instruction_files(root, "base")
                    self.assertEqual(str(caught.exception),
                                     f"{source}: cannot resolve XED path: {target}")
                    self.assertIs(caught.exception.__cause__, failure)
                    self.assertEqual(discover_instruction_files(root, "base"), [instruction])

    def test_build_root_resolution_failure_precedes_discovery(self) -> None:
        root = self.xed_root.resolve()
        original_resolve = Path.resolve
        for kind in (OSError, RuntimeError, ValueError):
            with self.subTest(kind=kind):
                failure = kind("injected build root resolution failure")

                def fail(path, *args, **kwargs):
                    if path == root:
                        raise failure
                    return original_resolve(path, *args, **kwargs)

                with patch.object(Path, "resolve", fail), patch(
                    "tools.isa.xed_model.discover_instruction_files"
                ) as discover:
                    with self.assertRaises(XedFormatError) as caught:
                        build_catalog(root, SOURCE, "base")
                    discover.assert_not_called()
                self.assertEqual(str(caught.exception),
                                 f"{root}: cannot resolve XED path: {root}")
                self.assertIs(caught.exception.__cause__, failure)
        self.assertEqual(build_catalog(root, SOURCE, "base"), self.catalog)

    def test_xed_type_inspection_errors_preserve_catalog(self) -> None:
        root = self.xed_root.resolve()
        datafiles = root / "datafiles"
        config = datafiles / "files.cfg"
        instruction = datafiles / "xed-mini.xed.txt"
        for scope in ("base", "all"):
            expected = build_catalog(root, SOURCE, scope)
            for target, source in (
                (datafiles, str(datafiles)),
                (config, str(config)),
                (instruction, f"{config}:1"),
            ):
                for kind in (PermissionError, OSError):
                    with self.subTest(scope=scope, target=target, kind=kind):
                        failure = kind("injected stat failure")

                        def fail(path):
                            if path == target:
                                raise failure
                            return os.stat(path)

                        with patch("tools.isa.xed_model._stat", side_effect=fail):
                            with self.assertRaises(XedFormatError) as caught:
                                build_catalog(root, SOURCE, scope)
                        self.assertEqual(str(caught.exception),
                                         f"{source}: cannot stat XED path: {target}")
                        self.assertIs(caught.exception.__cause__, failure)
                        self.assertEqual(build_catalog(root, SOURCE, scope), expected)

    def test_xed_wrong_path_types_preserve_catalog(self) -> None:
        root = self.xed_root.resolve()
        datafiles = root / "datafiles"
        config = datafiles / "files.cfg"
        instruction = datafiles / "xed-mini.xed.txt"
        for scope in ("base", "all"):
            expected = build_catalog(root, SOURCE, scope)
            for target, diagnostic in (
                (datafiles, f"XED datafiles directory not found: {datafiles}"),
                (config, f"XED configuration not found: {config}"),
                (instruction, f"{config}:1: instruction file not found: xed-mini.xed.txt"),
            ):
                with self.subTest(scope=scope, target=target):
                    backup = root / "saved-input"
                    target.rename(backup)
                    try:
                        if target == datafiles:
                            target.write_text("not a directory", encoding="utf-8")
                        else:
                            target.mkdir()
                        with self.assertRaises(XedFormatError) as caught:
                            build_catalog(root, SOURCE, scope)
                        self.assertEqual(str(caught.exception), diagnostic)
                    finally:
                        if target.is_dir():
                            target.rmdir()
                        elif target.exists():
                            target.unlink()
                        backup.rename(target)
                    self.assertEqual(build_catalog(root, SOURCE, scope), expected)

    def test_all_scope_requires_base_configuration_with_instruction_entries(self) -> None:
        root = self.xed_root.resolve()
        datafiles = root / "datafiles"
        config = datafiles / "files.cfg"
        original = config.read_bytes()
        extension = datafiles / "extension"
        extension.mkdir()
        (extension / "extra.txt").write_bytes(FIXTURE.read_bytes())
        (extension / "files-extra.cfg").write_text(
            "dec-instructions: extra.txt\n", encoding="utf-8"
        )
        expected = build_catalog(root, SOURCE, "all")
        self.assertEqual(expected["instruction_files"],
                         ["datafiles/extension/extra.txt", "datafiles/xed-mini.xed.txt"])
        for fault, diagnostic in (
            ("missing", f"XED configuration not found: {config}"),
            ("empty", f"{config}: no dec-instructions entries found in base configuration"),
        ):
            with self.subTest(fault=fault):
                try:
                    if fault == "missing":
                        config.unlink()
                    else:
                        config.write_text("# no instruction entries\n", encoding="utf-8")
                    with self.assertRaises(XedFormatError) as caught:
                        build_catalog(root, SOURCE, "all")
                    self.assertEqual(str(caught.exception), diagnostic)
                finally:
                    config.write_bytes(original)
                self.assertEqual(build_catalog(root, SOURCE, "all"), expected)

    def test_all_scope_counts_base_entry_even_if_extension_references_same_file(self) -> None:
        root = self.xed_root.resolve()
        datafiles = root / "datafiles"
        expected = [(datafiles / "xed-mini.xed.txt").resolve()]
        for dirname in ("a-extension", "z-extension"):
            with self.subTest(directory=dirname):
                extension = datafiles / dirname
                extension.mkdir()
                config = extension / "files-extra.cfg"
                try:
                    config.write_text("dec-instructions: ../xed-mini.xed.txt\n",
                                      encoding="utf-8")
                    for scope in ("base", "all"):
                        with self.subTest(scope=scope):
                            self.assertEqual(discover_instruction_files(root, scope), expected)
                finally:
                    config.unlink(missing_ok=True)
                    extension.rmdir()

    def test_duplicate_config_references_do_not_inflate_catalog(self) -> None:
        root = self.xed_root.resolve()
        datafiles = root / "datafiles"
        base = datafiles / "files.cfg"
        original = base.read_bytes()
        expected = {scope: build_catalog(root, SOURCE, scope)
                    for scope in ("base", "all")}
        base.write_bytes(original + b"dec-instructions: ./xed-mini.xed.txt\n")
        try:
            for scope in ("base", "all"):
                with self.subTest(scope=scope, config="base-only"):
                    self.assertEqual(build_catalog(root, SOURCE, scope), expected[scope])
            for dirname in ("a-extension", "z-extension"):
                extension = datafiles / dirname
                extension.mkdir()
                config = extension / "files-extra.cfg"
                try:
                    config.write_text("dec-instructions: ../xed-mini.xed.txt\n"
                                      "dec-instructions: .././xed-mini.xed.txt\n",
                                      encoding="utf-8")
                    for scope in ("base", "all"):
                        with self.subTest(scope=scope, config=dirname):
                            self.assertEqual(build_catalog(root, SOURCE, scope), expected[scope])
                finally:
                    config.unlink(missing_ok=True)
                    extension.rmdir()
        finally:
            base.write_bytes(original)

    def test_distinct_files_with_identical_records_preserve_provenance(self) -> None:
        root = self.xed_root.resolve()
        datafiles = root / "datafiles"
        baseline = {scope: build_catalog(root, SOURCE, scope)
                    for scope in ("base", "all")}
        for dirname in ("a-extension", "z-extension"):
            with self.subTest(dirname=dirname):
                extension = datafiles / dirname
                extension.mkdir()
                duplicate = extension / "copy.xed.txt"
                config = extension / "files-extra.cfg"
                try:
                    shutil.copyfile(datafiles / "xed-mini.xed.txt", duplicate)
                    config.write_text("dec-instructions: copy.xed.txt\n"
                                      "dec-instructions: ./copy.xed.txt\n",
                                      encoding="utf-8")
                    self.assertEqual(build_catalog(root, SOURCE, "base"), baseline["base"])
                    expected = copy.deepcopy(baseline["all"])
                    relative = duplicate.relative_to(root).as_posix()
                    expected["instruction_files"] = sorted(expected["instruction_files"] + [relative])
                    expected["statistics"]["source_files"] += 1
                    expected["statistics"]["parsed_records"] *= 2
                    expected["statistics"]["skipped_non_instruction_records"] *= 2
                    for form in expected["forms"]:
                        originals = form["provenance"][:]
                        form["provenance"] = sorted(
                            originals + [dict(item, file=relative) for item in originals],
                            key=lambda item: (item["file"], item["line"]))
                    self.assertEqual(build_catalog(root, SOURCE, "all"), expected)
                finally:
                    config.unlink(missing_ok=True)
                    duplicate.unlink(missing_ok=True)
                    extension.rmdir()
                self.assertEqual(build_catalog(root, SOURCE, "all"), baseline["all"])

    def test_all_scope_rejects_directory_named_extension_config(self) -> None:
        root = self.xed_root.resolve()
        expected = {scope: build_catalog(root, SOURCE, scope)
                    for scope in ("base", "all")}
        extension = root / "datafiles" / "zz-extension"
        extension.mkdir()
        config = extension / "files-extra.cfg"
        config.mkdir()
        self.assertEqual(build_catalog(root, SOURCE, "base"), expected["base"])
        with self.assertRaises(XedFormatError) as caught:
            build_catalog(root, SOURCE, "all")
        self.assertEqual(str(caught.exception),
                         f"XED configuration not found: {config}")
        config.rmdir()
        config.write_text("dec-instructions : ../xed-mini.xed.txt\n",
                          encoding="utf-8")
        self.assertEqual(build_catalog(root, SOURCE, "all"), expected["all"])

    def test_all_scope_extension_read_failures_preserve_catalog(self) -> None:
        root = self.xed_root.resolve()
        extension = root / "datafiles" / "zz-extension"
        extension.mkdir()
        config = extension / "files-extra.cfg"
        instruction = extension / "extra.txt"
        config.write_text("dec-instructions: extra.txt\n", encoding="utf-8")
        instruction.write_bytes(FIXTURE.read_bytes())
        expected = build_catalog(root, SOURCE, "all")
        self.assertIn("datafiles/zz-extension/extra.txt", expected["instruction_files"])
        original_read = Path.read_text
        for path, source in ((config, str(config)),
                             (instruction, instruction.relative_to(root).as_posix())):
            with self.subTest(path=path, fault="utf8"):
                original = path.read_bytes()
                try:
                    path.write_bytes(b"\xff")
                    with self.assertRaises(XedFormatError) as caught:
                        build_catalog(root, SOURCE, "all")
                    self.assertEqual(str(caught.exception),
                                     f"{source}: input is not UTF-8")
                    self.assertIsInstance(caught.exception.__cause__, UnicodeDecodeError)
                    self.assertEqual(build_catalog(root, SOURCE, "base"), self.catalog)
                finally:
                    path.write_bytes(original)
                self.assertEqual(build_catalog(root, SOURCE, "all"), expected)
            with self.subTest(path=path, fault="read"):
                failure = PermissionError("injected extension read refusal")

                def fail(target, *args, **kwargs):
                    if target == path:
                        raise failure
                    return original_read(target, *args, **kwargs)

                with patch.object(Path, "read_text", fail):
                    with self.assertRaises(XedFormatError) as caught:
                        build_catalog(root, SOURCE, "all")
                    self.assertEqual(str(caught.exception),
                                     f"{source}: cannot read XED input: {failure}")
                    self.assertIs(caught.exception.__cause__, failure)
                    self.assertEqual(build_catalog(root, SOURCE, "base"), self.catalog)
                self.assertEqual(build_catalog(root, SOURCE, "all"), expected)

    def test_all_scope_scan_errors_refuse_partial_catalog(self) -> None:
        root = self.xed_root.resolve()
        datafiles = root / "datafiles"
        extension = datafiles / "extension"
        extension.mkdir()
        (extension / "extra.txt").write_bytes(FIXTURE.read_bytes())
        (extension / "files-extra.cfg").write_text(
            "dec-instructions: extra.txt\n", encoding="utf-8"
        )
        expected = build_catalog(root, SOURCE, "all")
        self.assertEqual(expected["instruction_files"],
                         ["datafiles/extension/extra.txt", "datafiles/xed-mini.xed.txt"])
        original_scan = os.scandir
        for target in (datafiles, extension):
            for kind in (PermissionError, OSError, FileNotFoundError):
                with self.subTest(target=target, kind=kind):
                    failure = kind("injected scan failure")

                    def scan(path):
                        if Path(path) == target:
                            raise failure
                        return original_scan(path)

                    with patch.object(os, "scandir", scan):
                        with self.assertRaises(XedFormatError) as caught:
                            build_catalog(root, SOURCE, "all")
                        self.assertEqual(build_catalog(root, SOURCE, "base"), self.catalog)
                    self.assertIs(caught.exception.__cause__, failure)
                    self.assertIn("cannot scan XED configurations", str(caught.exception))
                    self.assertEqual(build_catalog(root, SOURCE, "all"), expected)

    def test_build_all_scope_resolution_errors_preserve_catalog(self) -> None:
        root = self.xed_root.resolve()
        datafiles = root / "datafiles"
        extension = datafiles / "extension"
        extension.mkdir()
        config = extension / "files-extra.cfg"
        instruction = extension / "extra.txt"
        instruction.write_bytes(FIXTURE.read_bytes())
        config.write_text("# extension\ndec-instructions: extra.txt\n", encoding="utf-8")
        expected = build_catalog(root, SOURCE, "all")
        self.assertEqual(expected["instruction_files"],
                         ["datafiles/extension/extra.txt", "datafiles/xed-mini.xed.txt"])
        original_resolve = Path.resolve
        for target, occurrence, source in (
            (root, 2, str(root)),
            (config, 1, str(config)),
            (instruction, 1, f"{config}:2"),
        ):
            for kind in (OSError, RuntimeError, ValueError):
                with self.subTest(target=target, kind=kind):
                    failure = kind("injected all-scope resolution failure")
                    calls = 0

                    def fail(path, *args, **kwargs):
                        nonlocal calls
                        if path == target:
                            calls += 1
                            if calls == occurrence:
                                raise failure
                        return original_resolve(path, *args, **kwargs)

                    with patch.object(Path, "resolve", fail):
                        with self.assertRaises(XedFormatError) as caught:
                            build_catalog(root, SOURCE, "all")
                    self.assertEqual(calls, occurrence)
                    self.assertEqual(str(caught.exception),
                                     f"{source}: cannot resolve XED path: {target}")
                    self.assertIs(caught.exception.__cause__, failure)
                    self.assertEqual(build_catalog(root, SOURCE, "all"), expected)

    def test_xed_text_utf8_errors_have_source_and_cause(self) -> None:
        config = self.xed_root / "datafiles" / "files.cfg"
        instruction = config.parent / "xed-mini.xed.txt"
        for path in (config, instruction):
            with self.subTest(path=path):
                original = path.read_bytes()
                try:
                    path.write_bytes(b"\xff")
                    with self.assertRaisesRegex(XedFormatError, re.escape(path.name) + ": input is not UTF-8") as caught:
                        build_catalog(self.xed_root, SOURCE, "base")
                    self.assertIsInstance(caught.exception.__cause__, UnicodeDecodeError)
                finally:
                    path.write_bytes(original)
                self.assertEqual(build_catalog(self.xed_root, SOURCE, "base"), self.catalog)

    def test_xed_text_read_errors_have_source_and_cause(self) -> None:
        config = self.xed_root / "datafiles" / "files.cfg"
        instruction = config.parent / "xed-mini.xed.txt"
        original_read = Path.read_text
        for path in (config, instruction):
            with self.subTest(path=path):
                def fail(target, *args, **kwargs):
                    if target == path.resolve():
                        raise PermissionError("injected read refusal")
                    return original_read(target, *args, **kwargs)

                with patch.object(Path, "read_text", fail):
                    with self.assertRaisesRegex(XedFormatError, re.escape(path.name) + ": cannot read XED input") as caught:
                        build_catalog(self.xed_root, SOURCE, "base")
                    self.assertIsInstance(caught.exception.__cause__, PermissionError)
                self.assertEqual(build_catalog(self.xed_root, SOURCE, "base"), self.catalog)

    def test_empty_overlay_makes_no_implicit_support_claims(self) -> None:
        counts = validate_support(self.catalog, empty_support(), REPO_ROOT)
        for stage in counts.values():
            self.assertEqual(stage["missing"], 3)
            self.assertEqual(stage["verified"], 0)
        rendered = render_summary(self.catalog, empty_support(), counts)
        self.assertIn("| Decode | 3 | 0 | 0 | 0 | 0 |", rendered)
        self.assertIn("Cataloguing an XED entry does not prove", rendered)

    def test_summary_refuses_contradictory_form_count(self) -> None:
        support = empty_support()
        counts = validate_support(self.catalog, support, REPO_ROOT)
        baseline = render_summary(self.catalog, support, counts)
        self.assertIn("| Catalogued XED entries | 3 |", baseline)
        for invalid in (0, 4, True, "3", 3.0, None):
            with self.subTest(invalid=invalid):
                catalog = copy.deepcopy(self.catalog)
                catalog["statistics"]["catalogued_forms"] = invalid
                with self.assertRaisesRegex(XedFormatError, "catalog.statistics.catalogued_forms does not match catalog.forms"):
                    render_summary(catalog, support, counts)
        catalog = copy.deepcopy(self.catalog)
        del catalog["statistics"]["catalogued_forms"]
        with self.assertRaisesRegex(XedFormatError, "catalog.statistics.catalogued_forms does not match catalog.forms"):
            render_summary(catalog, support, counts)
        self.assertEqual(render_summary(self.catalog, support, counts), baseline)

    def test_summary_rejects_inconsistent_extension_statistics(self) -> None:
        support = empty_support()
        counts = validate_support(self.catalog, support, REPO_ROOT)
        baseline = render_summary(self.catalog, support, counts)
        groups = self.catalog["statistics"]["extensions"]
        total = sum(groups.values())
        name = next(iter(groups))
        other = "SYNTHETIC-NOT-IN-CATALOG"
        self.assertNotIn(other, groups)
        for invalid in (
            None, {other: total}, {**groups, name: str(groups[name])},
            {**groups, name: True}, {**groups, name: float(groups[name])},
            {**groups, other: 0}, {**groups, name: -1},
            {**groups, name: groups[name] + 1},
        ):
            with self.subTest(invalid=invalid):
                changed = copy.deepcopy(self.catalog)
                changed["statistics"]["extensions"] = invalid
                with self.assertRaisesRegex(XedFormatError, "catalog.statistics.extensions"):
                    render_summary(changed, support, counts)
        self.assertEqual(render_summary(self.catalog, support, counts), baseline)
        unspecified = copy.deepcopy(self.catalog)
        for form in unspecified["forms"]:
            form["extension"] = None
        unspecified["statistics"]["extensions"] = {"UNSPECIFIED": total}
        self.assertIn(f"| UNSPECIFIED | {total} |", render_summary(unspecified, support, counts))

    def test_summary_refuses_inconsistent_inventory_metadata(self) -> None:
        support = empty_support()
        counts = validate_support(self.catalog, support, REPO_ROOT)
        baseline = render_summary(self.catalog, support, counts)
        for field in ("unique_iclasses", "forms_with_iform",
                      "forms_without_iform", "forms_with_repeated_patterns"):
            value = self.catalog["statistics"][field]
            for bad in (value + 1, str(value), True, None):
                with self.subTest(field=field, bad=bad):
                    changed = copy.deepcopy(self.catalog)
                    changed["statistics"][field] = bad
                    with self.assertRaisesRegex(XedFormatError, field):
                        render_summary(changed, support, counts)
            changed = copy.deepcopy(self.catalog)
            del changed["statistics"][field]
            with self.assertRaisesRegex(XedFormatError, field):
                render_summary(changed, support, counts)
        for field in ("iclass", "iforms", "patterns"):
            with self.subTest(missing_metadata=field):
                changed = copy.deepcopy(self.catalog)
                del changed["forms"][0][field]
                with self.assertRaisesRegex(XedFormatError, "invalid inventory metadata"):
                    render_summary(changed, support, counts)
        self.assertEqual(render_summary(self.catalog, support, counts), baseline)

    def test_summary_checks_record_accounting_and_provenance(self) -> None:
        support = empty_support()
        counts = validate_support(self.catalog, support, REPO_ROOT)
        expected = render_summary(self.catalog, support, counts)
        for name in ("source_files", "parsed_records", "skipped_non_instruction_records"):
            for value in (None, -1, True, 1.0, "1"):
                with self.subTest(name=name, value=value):
                    bad = copy.deepcopy(self.catalog)
                    bad["statistics"][name] = value
                    with self.assertRaisesRegex(XedFormatError, "nonnegative integer"):
                        render_summary(bad, support, counts)
        for mutate, diagnostic in (
            (lambda c: c["instruction_files"].append(c["instruction_files"][0]), "duplicate paths"),
            (lambda c: c["statistics"].update(source_files=0), "source_files does not match"),
            (lambda c: c["statistics"].update(parsed_records=0), "parsed_records does not match"),
            (lambda c: c["forms"][0]["provenance"].clear(), "must have record provenance"),
            (lambda c: c["forms"][0]["provenance"].append(c["forms"][0]["provenance"][0]),
             "duplicate catalog record provenance"),
            (lambda c: c["forms"][0]["provenance"][0].update(file="unknown.txt"),
             "invalid catalog record provenance"),
            (lambda c: c["forms"][0]["provenance"][0].update(line=True),
             "invalid catalog record provenance"),
        ):
            with self.subTest(diagnostic=diagnostic):
                bad = copy.deepcopy(self.catalog)
                mutate(bad)
                with self.assertRaisesRegex(XedFormatError, diagnostic):
                    render_summary(bad, support, counts)
        self.assertEqual(render_summary(self.catalog, support, counts), expected)

    def test_unknown_form_claim_is_rejected(self) -> None:
        support = empty_support()
        support["forms"] = {"xed:does-not-exist": {}}
        with self.assertRaisesRegex(XedFormatError, "unknown form IDs"):
            validate_support(self.catalog, support, REPO_ROOT)

    def test_translation_without_decode_and_semantics_is_rejected(self) -> None:
        form_id = self.catalog["forms"][0]["id"]
        support = empty_support()
        support["forms"] = {
            form_id: {
                "decode": missing_stage(),
                "semantics": missing_stage(),
                "translation": {
                    "state": "verified",
                    "evidence": ["test:tests/isa/test_xed_import.py::fixture"],
                },
                "verification": missing_stage(),
            }
        }
        with self.assertRaisesRegex(XedFormatError, "translation cannot be implemented"):
            validate_support(self.catalog, support, REPO_ROOT)

    def test_full_verification_cannot_skip_translation(self) -> None:
        form_id = self.catalog["forms"][0]["id"]
        support = empty_support()
        support["forms"] = {
            form_id: {
                "decode": {
                    "state": "verified",
                    "evidence": ["test:tests/isa/test_xed_import.py::fixture"],
                },
                "semantics": {
                    "state": "verified",
                    "evidence": ["test:tests/isa/test_xed_import.py::fixture"],
                },
                "translation": missing_stage(),
                "verification": {
                    "state": "verified",
                    "evidence": ["test:tests/isa/test_xed_import.py::fixture"],
                },
            }
        }
        with self.assertRaisesRegex(XedFormatError, "full verification requires"):
            validate_support(self.catalog, support, REPO_ROOT)

    def test_exact_decode_claim_with_real_evidence_is_accepted(self) -> None:
        form_id = self.catalog["forms"][0]["id"]
        support = empty_support()
        support["forms"] = {
            form_id: {
                "decode": {
                    "state": "verified",
                    "evidence": ["test:tests/isa/test_xed_import.py::fixture"],
                },
                "semantics": missing_stage(),
                "translation": missing_stage(),
                "verification": missing_stage(),
                "comment": "Parser-only evidence; no semantic claim.",
            }
        }
        counts = validate_support(self.catalog, support, REPO_ROOT)
        self.assertEqual(counts["decode"]["verified"], 1)
        self.assertEqual(counts["semantics"]["missing"], 3)

    def test_missing_evidence_path_is_rejected(self) -> None:
        form_id = self.catalog["forms"][0]["id"]
        support = empty_support()
        support["forms"] = {
            form_id: {
                "decode": {
                    "state": "verified",
                    "evidence": ["test:tests/isa/not-present.py::fixture"],
                },
                "semantics": missing_stage(),
                "translation": missing_stage(),
                "verification": missing_stage(),
            }
        }
        with self.assertRaisesRegex(XedFormatError, "evidence path does not exist"):
            validate_support(self.catalog, support, REPO_ROOT)

    def test_evidence_path_cannot_escape_repository(self) -> None:
        form_id = self.catalog["forms"][0]["id"]
        outside = self.xed_root.parent / "outside.txt"
        outside.write_text("not repository evidence", encoding="utf-8")
        support = empty_support()
        support["forms"] = {
            form_id: {
                "decode": {
                    "state": "partial",
                    "evidence": ["code:../outside.txt"],
                },
                "semantics": missing_stage(),
                "translation": missing_stage(),
                "verification": missing_stage(),
            }
        }
        with self.assertRaisesRegex(XedFormatError, "escapes the repository"):
            validate_support(self.catalog, support, self.xed_root)

    def test_command_alone_cannot_mark_a_stage_verified(self) -> None:
        form_id = self.catalog["forms"][0]["id"]
        support = empty_support()
        support["forms"] = {
            form_id: {
                "decode": {
                    "state": "verified",
                    "evidence": ["command:python decoder_smoke.py"],
                },
                "semantics": missing_stage(),
                "translation": missing_stage(),
                "verification": missing_stage(),
            }
        }
        with self.assertRaisesRegex(XedFormatError, "requires test: or hardware:"):
            validate_support(self.catalog, support, REPO_ROOT)

    def test_unknown_overlay_field_is_rejected(self) -> None:
        support = empty_support()
        support["auto_promote_iclass"] = True
        with self.assertRaisesRegex(XedFormatError, "unexpected fields"):
            validate_support(self.catalog, support, REPO_ROOT)


if __name__ == "__main__":
    unittest.main()
