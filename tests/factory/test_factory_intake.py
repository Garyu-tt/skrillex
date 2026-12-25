# SPDX-License-Identifier: GPL-2.0-or-later
import copy
import json
import hashlib
import os
import subprocess
import unittest
import tempfile
from unittest.mock import patch
from pathlib import Path
from tools.factory_intake import helper_index, lookup, lookup_helper, lookup_artifact, read, read_verified, audit

REGISTRY = json.loads(Path("tools/factory-intake-r112.json").read_text())

class IntakeLookup(unittest.TestCase):
    def test_git_operations_are_bounded_and_timeout_is_diagnostic(self):
        import contextlib
        import io
        from tools.factory_intake import git, main
        with patch("tools.factory_intake.subprocess.check_output", return_value="ok") as command:
            self.assertEqual(git(Path("."), "cat-file", "-t", "abc"), "ok")
            self.assertGreater(command.call_args.kwargs.get("timeout", 0), 0)
        err = io.StringIO()
        timeout = subprocess.TimeoutExpired(["git", "bundle", "verify"], 1)
        with patch("sys.argv", ["factory_intake", "--archive", "missing"]), patch("tools.factory_intake.read", side_effect=timeout), contextlib.redirect_stderr(err), self.assertRaises(SystemExit) as exc:
            main()
        self.assertEqual(exc.exception.code, 1)
        self.assertIn("factory intake:", err.getvalue())
        self.assertIn("timed out", err.getvalue())
        self.assertNotIn("Traceback", err.getvalue())

    def test_registry_family_count_budget_precedes_archive_access(self):
        family = REGISTRY["families"][0]
        families = [dict(family, id=f"family-{i}") for i in range(129)]
        with patch("tools.factory_intake.read") as reader:
            with self.assertRaisesRegex(ValueError, "registry family count"):
                audit(Path("."), Path("."), dict(REGISTRY, families=families))
            reader.assert_not_called()
        with patch("tools.factory_intake.read", side_effect=ValueError("archive reached")) as reader:
            with self.assertRaisesRegex(ValueError, "archive reached"):
                audit(Path("."), Path("."), dict(REGISTRY, families=families[:-1]))
            reader.assert_called_once()

    def test_registry_unsupported_opcode_precedes_archive_access(self):
        family = REGISTRY["families"][0]
        for opcodes in (["ff"], ["c0", "90"], ["80"]):
            with self.subTest(opcodes=opcodes), patch("tools.factory_intake.read") as reader:
                with self.assertRaisesRegex(ValueError, "registry opcode"):
                    audit(Path("."), Path("."), dict(REGISTRY, families=[dict(family, opcode=opcodes)]))
                reader.assert_not_called()

    def test_registry_unsupported_shift_groups_precede_archive_access(self):
        for family, groups, raw in (
            (REGISTRY["families"][0], [6], "c1 f0 04"),
            (REGISTRY["families"][1], [0], "d0 c0"),
            (REGISTRY["families"][1], [3], "66 d1 d8"),
        ):
            registry = dict(REGISTRY, families=[dict(family, groups=groups)])
            with self.subTest(raw=raw), patch("tools.factory_intake.read") as reader:
                with self.assertRaisesRegex(ValueError, "registry groups"):
                    audit(Path("."), Path("."), registry)
                reader.assert_not_called()
                self.assertEqual(lookup(raw, registry), [])

    def test_registry_candidate_pr_budget_precedes_archive_access(self):
        family = REGISTRY["families"][0]
        for candidates in (list(range(1, 130)), list(range(1, 130)) + [True]):
            with self.subTest(count=len(candidates)), patch("tools.factory_intake.read") as reader:
                with self.assertRaisesRegex(ValueError, "registry candidate PR count"):
                    audit(Path("."), Path("."), dict(REGISTRY, families=[dict(family, candidate_prs=candidates)]))
                reader.assert_not_called()
        with patch("tools.factory_intake.read", side_effect=ValueError("archive reached")) as reader:
            with self.assertRaisesRegex(ValueError, "archive reached"):
                audit(Path("."), Path("."), dict(REGISTRY, families=[dict(family, candidate_prs=list(range(1, 129)))]))
            reader.assert_called_once()

    def test_conflicting_receipt_hashes_precede_archive_access(self):
        family = REGISTRY["families"][0]
        second = dict(family, id="second", receipt_sha256="0" * 64)
        with patch("tools.factory_intake.read") as reader:
            with self.assertRaisesRegex(ValueError, "conflicting receipt hash"):
                audit(Path("."), Path("."), dict(REGISTRY, families=[family, second]))
            reader.assert_not_called()
        with patch("tools.factory_intake.read", side_effect=ValueError("archive reached")) as reader:
            with self.assertRaisesRegex(ValueError, "archive reached"):
                audit(Path("."), Path("."), dict(REGISTRY, families=[family, dict(family, id="second")]))
            reader.assert_called_once()

    def test_conflicting_receipt_scope_precedes_archive_access(self):
        family = REGISTRY["families"][0]
        for changes in ({"templates": family["templates"] + 1},
                        {"logical_sha256": "0" * 64}):
            second = dict(family, id="second", **changes)
            with self.subTest(changes=changes), patch("tools.factory_intake.read") as reader:
                with self.assertRaisesRegex(ValueError, "conflicting receipt scope"):
                    audit(Path("."), Path("."), dict(REGISTRY, families=[family, second]))
                reader.assert_not_called()

    def test_registry_schema_type(self):
        # Reject malformed registry metadata before touching the archive.
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for schema in (True, 1.0, "1", None):
                with self.subTest(schema=schema), self.assertRaises(ValueError):
                    audit(root, root, {"schema": schema})

    def test_invalid_opcode_query_precedes_archive_access(self):
        from tools.factory_intake import main
        for raw in ("zz", "0", "66 c1 e", "66\x00c1", "", "  ", "90 " * 16):
            with self.subTest(raw=raw), patch("sys.argv", ["factory_intake", "--archive", "missing", "--opcode", raw]), patch("tools.factory_intake.read") as reader:
                with self.assertRaises(SystemExit) as exc:
                    main()
                self.assertEqual(exc.exception.code, 2)
                reader.assert_not_called()

    def test_cli_evidence_errors_are_diagnostic(self):
        import contextlib
        import io
        from tools.factory_intake import main
        for error in (ValueError("bad evidence"), OSError("unreadable evidence"),
                      subprocess.CalledProcessError(1, ["git", "bundle", "verify"])):
            with self.subTest(error=error), patch("sys.argv", ["factory_intake", "--archive", "missing"]), patch("tools.factory_intake.read", side_effect=error):
                out, err = io.StringIO(), io.StringIO()
                with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err), self.assertRaises(SystemExit) as exc:
                    main()
                self.assertEqual(exc.exception.code, 1)
                self.assertEqual(out.getvalue(), "")
                self.assertIn("factory intake:", err.getvalue())
                self.assertIn(str(error), err.getvalue())

    def test_deep_json_evidence_is_diagnostic(self):
        import contextlib
        import io
        from tools.factory_intake import main
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "tools").mkdir()
            path = root / "tools/factory-intake-r112.json"
            path.write_text("[" * 10000 + "0" + "]" * 10000)
            with self.assertRaisesRegex(ValueError, "JSON nesting"):
                read(path)
            err = io.StringIO()
            with patch("sys.argv", ["factory_intake", "--root", str(root), "--archive", str(root)]), contextlib.redirect_stderr(err), self.assertRaises(SystemExit) as exc:
                main()
            self.assertEqual(exc.exception.code, 1)
            self.assertIn("JSON nesting", err.getvalue())
            self.assertNotIn("Traceback", err.getvalue())

    def test_json_evidence_size_limit(self):
        # Both the ordinary and hash-pinned JSON reader must bound allocation.
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "evidence.json"
            for data, accepted in ((b'{"a":1}', True), (b'{"a":1} ', False),
                                   (b' ' * 64, False), (b'', False)):
                with self.subTest(data=data):
                    path.write_bytes(data)
                    digest = hashlib.sha256(data).hexdigest()
                    with patch("tools.factory_intake.MAX_JSON_BYTES", 7):
                        for reader in (lambda: read(path), lambda: read_verified(path, digest)):
                            if accepted:
                                self.assertEqual(reader(), {"a": 1})
                            else:
                                with self.assertRaisesRegex(ValueError, "JSON evidence size"):
                                    reader()

    def test_bundle_snapshot_size_limit(self):
        from tools.factory_intake import snapshot_bundle
        with tempfile.TemporaryDirectory() as tmp:
            src, dst = Path(tmp) / "bundle", Path(tmp) / "snapshot"
            for data, accepted in ((b"1234", True), (b"12345", False), (b"", False)):
                with self.subTest(data=data), patch("tools.factory_intake.MAX_BUNDLE_BYTES", 4):
                    src.write_bytes(data)
                    if accepted:
                        snapshot_bundle(src, dst)
                        self.assertEqual(dst.read_bytes(), data)
                    else:
                        with self.assertRaisesRegex(ValueError, "bundle size"):
                            snapshot_bundle(src, dst)
                        self.assertLessEqual(dst.stat().st_size, 4)

    def test_hash_evidence_size_limit(self):
        from tools.factory_intake import sha
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "backend.c"
            for data in (b"", b"1234"):
                path.write_bytes(data)
                with patch("tools.factory_intake.MAX_HASH_BYTES", 4, create=True):
                    self.assertEqual(sha(path), hashlib.sha256(data).hexdigest())
            path.write_bytes(b"12345")
            with patch("tools.factory_intake.MAX_HASH_BYTES", 4, create=True):
                with self.assertRaisesRegex(ValueError, "hash evidence size"):
                    sha(path)

    def test_backend_requires_regular_source_not_symlink(self):
        from tools.factory_intake import backend_sha
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / "source"
            source.mkdir()
            backend = source / "usir.c"
            external = root / "external.c"
            external.write_bytes(b"code")
            backend.symlink_to(external)
            with self.assertRaisesRegex(ValueError, "backend.*regular"):
                backend_sha(backend)
            backend.unlink()
            backend.write_bytes(b"code")
            with patch("tools.factory_intake.MAX_BACKEND_BYTES", 4):
                self.assertEqual(backend_sha(backend), hashlib.sha256(b"code").hexdigest())
                backend.write_bytes(b"")
                with self.assertRaisesRegex(ValueError, "backend size"):
                    backend_sha(backend)
                backend.write_bytes(b"12345")
                with self.assertRaisesRegex(ValueError, "backend size"):
                    backend_sha(backend)
            backend.write_bytes(b"code")
            source.rename(root / "actual")
            source.symlink_to(root / "actual", target_is_directory=True)
            with self.assertRaisesRegex(ValueError, "backend.*regular"):
                backend_sha(backend)

    @unittest.skipUnless(os.open in os.supports_dir_fd and hasattr(os, "O_NOFOLLOW"), "requires POSIX directory descriptors")
    def test_backend_directory_swap_does_not_hash_unrelated_file(self):
        from tools.factory_intake import backend_sha
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / "source"
            source.mkdir()
            (source / "usir.c").write_bytes(b"original")
            outside = root / "outside"
            outside.mkdir()
            (outside / "usir.c").write_bytes(b"unrelated")
            real_open = os.open
            swapped = False
            def swap_at_open(path, flags, *args, **kwargs):
                nonlocal swapped
                if not swapped and Path(path).name in ("source", "usir.c"):
                    swapped = True
                    source.rename(root / "original")
                    source.symlink_to(outside, target_is_directory=True)
                return real_open(path, flags, *args, **kwargs)
            with patch("tools.factory_intake.os.open", side_effect=swap_at_open):
                with self.assertRaises((OSError, ValueError)):
                    backend_sha(source / "usir.c")
            self.assertTrue(swapped)

    def test_backend_regular_file_replacement_before_open(self):
        from tools.factory_intake import backend_sha
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / "source"
            source.mkdir()
            backend = source / "usir.c"
            backend.write_bytes(b"original")
            replacement = root / "replacement.c"
            replacement.write_bytes(b"unrelated")
            real_open = os.open
            swapped = False
            def swap_at_open(path, flags, *args, **kwargs):
                nonlocal swapped
                if not swapped and Path(path).name == "usir.c":
                    swapped = True
                    replacement.replace(backend)
                return real_open(path, flags, *args, **kwargs)
            with patch("tools.factory_intake.os.open", side_effect=swap_at_open):
                with self.assertRaisesRegex(ValueError, "changed before open"):
                    backend_sha(backend)
            self.assertTrue(swapped)
            self.assertEqual(backend_sha(backend), hashlib.sha256(b"unrelated").hexdigest())

    def test_regular_evidence_replacement_before_open(self):
        from tools.factory_intake import read_json_bytes, sha, snapshot_bundle
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            path, replacement = root / "evidence", root / "replacement"
            real_open = os.open
            for reader in (read_json_bytes, sha,
                           lambda p: snapshot_bundle(p, root / "snapshot")):
                path.write_bytes(b"original")
                replacement.write_bytes(b"replacement")
                def swap_at_open(candidate, *args, **kwargs):
                    if candidate == path:
                        replacement.replace(path)
                    return real_open(candidate, *args, **kwargs)
                with self.subTest(reader=reader), patch("tools.factory_intake.os.open", side_effect=swap_at_open):
                    with self.assertRaisesRegex(ValueError, "evidence changed before open"):
                        reader(path)
                self.assertFalse((root / "snapshot").exists())

    def test_evidence_mutation_during_read_is_rejected(self):
        from contextlib import contextmanager
        from tools.factory_intake import backend_sha, read_json_bytes, sha, snapshot_bundle
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            path = root / "evidence"
            real_fdopen = os.fdopen
            for reader in (backend_sha, read_json_bytes, sha,
                           lambda p: snapshot_bundle(p, root / "snapshot")):
                path.write_bytes(b"original")
                @contextmanager
                def mutate_after_read(fd, *args, **kwargs):
                    with real_fdopen(fd, *args, **kwargs) as stream:
                        class Reader:
                            def fileno(self):
                                return stream.fileno()
                            def read(self, count):
                                data = stream.read(count)
                                if data and path.stat().st_size == 8:
                                    with path.open("ab") as writer:
                                        writer.write(b"changed")
                                return data
                        yield Reader()
                with self.subTest(reader=reader), patch("tools.factory_intake.os.fdopen", side_effect=mutate_after_read):
                    with self.assertRaisesRegex(ValueError, "changed during read"):
                        reader(path)
                self.assertEqual(path.read_bytes(), b"originalchanged")
            self.assertEqual(sha(path), hashlib.sha256(b"originalchanged").hexdigest())

    def test_nonregular_evidence_rejected(self):
        # Use a subprocess timeout so a regression cannot hang the test runner.
        import sys
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            candidates = [root]
            if hasattr(os, "mkfifo"):
                fifo = root / "evidence.fifo"
                os.mkfifo(fifo)
                candidates.append(fifo)
            code = """from pathlib import Path
from tools.factory_intake import read, read_verified, snapshot_bundle, sha
import sys
p, dst = map(Path, sys.argv[1:])
for fn in (lambda: read(p), lambda: read_verified(p, "0"*64),
           lambda: snapshot_bundle(p, dst), lambda: sha(p)):
    try:
        fn()
    except ValueError as exc:
        assert "regular file" in str(exc), str(exc)
    else:
        raise AssertionError("accepted special file")
assert not dst.exists()
"""
            for candidate in candidates:
                with self.subTest(candidate=candidate):
                    result = subprocess.run([sys.executable, "-c", code, str(candidate),
                                             str(root / "snapshot")],
                                            capture_output=True, text=True, timeout=3)
                    self.assertEqual(result.returncode, 0, result.stderr)

    def test_current_blocker(self):
        self.assertEqual(lookup("66 c1 eb 04", REGISTRY), ["amd64.group2.immediate-register"])
    def test_register_shift(self):
        for raw in ("d0 e8","d2 f8","66 d1 e0","66 41 d3 eb"):
            self.assertEqual(lookup(raw, REGISTRY), ["amd64.group2.narrow-register-one-cl"])
    def test_rejected(self):
        for raw in ("","66 c1 eb","66 c1 2b 04","f0 66 c1 eb 04","c1 f0 04","66 c0 e8 04",
                    "d1 e0","66 48 d1 e0","66 c1 eb 04 90","d0 c0"):
            self.assertEqual(lookup(raw, REGISTRY), [])


class HelperIndex(unittest.TestCase):
    def setUp(self):
        self.coverage = {
            "schema": 1,
            "scope": "bounded_helper_evidence_not_guest_isa_or_runtime_coverage",
            "catalog_helpers": 3, "qualified_names": 2, "remaining_count": 1,
            "qualified": {"fadd_d": "R1", "vadd_vv_b": "R1"},
            "remaining": ["csrr"],
            "evidence": [{"revision": "R1", "helpers": 2, "cases_per_host": 32,
                          "manifest_sha256": "a" * 64, "receipt_sha256": "b" * 64}]
        }

    def test_exact_lookup(self):
        index = helper_index(self.coverage)
        self.assertEqual(len(index), 3)
        found = lookup_helper("fadd_d", index)
        self.assertEqual(found["status"], "factory_qualified")
        self.assertEqual(found["revision"], "R1")
        self.assertEqual(found["evidence"]["receipt_sha256"], "b" * 64)
        self.assertEqual(lookup_helper("csrr", index)["status"], "not_qualified")
        for name in ("FADD_D", "fadd", "SHR"):
            self.assertEqual(lookup_helper(name, index)["status"], "unknown")
        self.assertTrue(all(not x["runtime_admitted"] for x in index.values()))

    def test_invalid_helper_query_precedes_archive_access(self):
        index = helper_index(self.coverage)
        for name in ("", " ", "../fadd_d", "fadd-d", "fadd\x00d", "λ", 42, []):
            with self.subTest(name=name), patch("tools.factory_intake.read") as reader:
                with self.assertRaisesRegex(ValueError, "invalid helper query"):
                    audit(Path("."), Path("."), REGISTRY, helper=name)
                reader.assert_not_called()
            with self.subTest(lookup=name), self.assertRaisesRegex(ValueError, "invalid helper query"):
                lookup_helper(name, index)
        self.assertEqual(lookup_helper("unknown_helper", index)["status"], "unknown")

    def test_helper_symbols_require_identifier_start(self):
        for name in ("7", "9fadd_d", "0xff"):
            with self.subTest(name=name):
                with self.assertRaisesRegex(ValueError, "invalid helper query"):
                    lookup_helper(name, {})
                for field, value in (("remaining", [name]),
                                     ("qualified", {name: "R1", "vadd_vv_b": "R1"})):
                    with self.assertRaisesRegex(ValueError, "helper name"):
                        helper_index(dict(self.coverage, **{field: value}))
        valid = helper_index(dict(self.coverage, remaining=["_helper2"]))
        self.assertEqual(lookup_helper("_helper2", valid)["status"], "not_qualified")

    def test_helper_index_budget_precedes_name_validation(self):
        # A compact JSON can otherwise expand into a much larger dict of
        # per-helper records. Check both declared and actual counts first.
        for changes in ({"catalog_helpers": 4, "remaining_count": 2,
                         "remaining": ["csrr", "extra"]},
                        {"catalog_helpers": 4},
                        {"remaining": ["csrr", "extra"]},
                        {"qualified": {"a": "R1", "b": "R1", "c": "R1"}}):
            with self.subTest(changes=changes), \
                 patch("tools.factory_intake.MAX_HELPER_ENTRIES", 3, create=True), \
                 patch("tools.factory_intake.valid_helper_name") as validate:
                with self.assertRaisesRegex(ValueError, "helper index budget"):
                    helper_index(dict(self.coverage, **changes))
                validate.assert_not_called()
        with patch("tools.factory_intake.MAX_HELPER_ENTRIES", 3, create=True):
            self.assertEqual(len(helper_index(self.coverage)), 3)

    def test_evidence_count_cannot_exceed_qualified_helpers(self):
        # Each evidence revision must account for at least one helper.
        # Reject an impossible list before visiting arbitrary entries.
        malformed = dict(self.coverage, evidence=[None, None, None])
        with self.assertRaisesRegex(ValueError, "evidence count budget"):
            helper_index(malformed)
        two = copy.deepcopy(self.coverage)
        first = two["evidence"][0]
        first["helpers"] = 1
        two["evidence"].append(dict(first, revision="R2"))
        two["qualified"]["vadd_vv_b"] = "R2"
        self.assertEqual(len(helper_index(two)), 3)

    def test_invalid_catalog(self):
        for key, value in (
            ("schema", True), ("schema", 1.0), ("catalog_helpers", 3.0),
            ("qualified_names", 2.0), ("remaining_count", True), ("remaining_count", 1.0),
            ("schema", 2), ("scope", "guest_isa"), ("catalog_helpers", 4),
            ("qualified_names", 1), ("remaining_count", 2),
            ("remaining", ["fadd_d"]), ("remaining", ["csrr", "csrr"]),
            ("qualified", {"fadd_d": "R2", "vadd_vv_b": "R1"}),
            ("qualified", {"../bad": "R1", "vadd_vv_b": "R1"}),
        ):
            with self.subTest(key=key, value=value):
                invalid = copy.deepcopy(self.coverage)
                invalid[key] = value
                with self.assertRaises(ValueError):
                    helper_index(invalid)

    def test_missing_required_evidence_fields(self):
        for key in self.coverage:
            malformed = copy.deepcopy(self.coverage)
            del malformed[key]
            with self.subTest(coverage_key=key), self.assertRaises(ValueError):
                helper_index(malformed)
        for value in (None, [], "coverage", 1):
            with self.subTest(coverage=value), self.assertRaises(ValueError):
                helper_index(value)
        for key in self.coverage["evidence"][0]:
            malformed = copy.deepcopy(self.coverage)
            del malformed["evidence"][0][key]
            with self.subTest(entry_key=key), self.assertRaises(ValueError):
                helper_index(malformed)

    def test_evidence_container_types(self):
        empty = dict(self.coverage, catalog_helpers=1, qualified_names=0,
                     qualified={}, remaining=["csrr"], evidence=[])
        self.assertEqual(helper_index(empty)["csrr"]["status"], "not_qualified")
        for bad in ({}, "", None, 0, False, [None], ["R1"], [[]]):
            with self.subTest(evidence=bad), self.assertRaises(ValueError):
                helper_index(dict(empty, evidence=bad))

    def test_invalid_evidence(self):
        # Exercise the actual on-disk JSON loader as well as the typed index.
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "evidence.json"
            path.write_text('{"revision":"R1","nested":{"helpers":2}}', encoding="utf-8")
            self.assertEqual(read(path), {"revision": "R1", "nested": {"helpers": 2}})
            for raw in ('{"schema":2,"schema":1}',
                        '{"nested":{"helpers":1,"helpers":2}}',
                        '{"value":NaN}', '{"value":Infinity}', '{"value":-Infinity}',
                        '{"value":1e999}', '{"nested":{"value":-1e999}}'):
                with self.subTest(raw=raw):
                    path.write_text(raw, encoding="utf-8")
                    with self.assertRaises(ValueError):
                        read(path)
        for key, value in (("helpers", 1), ("helpers", 2.0), ("cases_per_host", 0),
                           ("receipt_sha256", "not-a-digest")):
            invalid = copy.deepcopy(self.coverage)
            invalid["evidence"][0][key] = value
            with self.assertRaises(ValueError):
                helper_index(invalid)
        for revision in (True, 1, 1.0, None, "", [], {}):
            with self.subTest(revision=revision):
                invalid = copy.deepcopy(self.coverage)
                invalid["evidence"][0]["revision"] = revision
                invalid["qualified"] = {"fadd_d": revision, "vadd_vv_b": revision}
                with self.assertRaises(ValueError):
                    helper_index(invalid)
        invalid = copy.deepcopy(self.coverage)
        invalid["evidence"].append(copy.deepcopy(invalid["evidence"][0]))
        with self.assertRaises(ValueError):
            helper_index(invalid)


class ManifestTypes(unittest.TestCase):
    def test_registry_requires_exact_hash_identities_before_archive_access(self):
        for key in ("source_commit", "source_tree", "archive_commit",
                    "bundle_sha256", "coverage_sha256"):
            for value in (None, True, "", "HEAD", "--help", "a" * 39, "z" * 64):
                invalid = dict(REGISTRY, **{key: value})
                with self.subTest(key=key, value=value), patch("tools.factory_intake.read") as read_mock:
                    with self.assertRaisesRegex(ValueError, "registry identity"):
                        audit(Path("."), Path("."), invalid)
                    read_mock.assert_not_called()

    def test_registry_family_shape_before_archive_access(self):
        family = REGISTRY["families"][0]
        invalid = [None, [], "", {}, dict(REGISTRY, families=None),
                   dict(REGISTRY, families={}), dict(REGISTRY, families=[None]),
                   dict(REGISTRY, families=[family, family])]
        for key, value in (("id", ""), ("id", []), ("candidate_prs", None),
                           ("candidate_prs", [True]), ("candidate_prs", [0]), ("candidate_prs", [147, 147]),
                           ("admission", None), ("admission", "")):
            invalid.append(dict(REGISTRY, families=[dict(family, **{key: value})]))
        for key in ("id", "candidate_prs", "admission"):
            invalid.append(dict(REGISTRY, families=[{k: v for k, v in family.items() if k != key}]))
        for registry in invalid:
            with self.subTest(registry=registry), patch("tools.factory_intake.read") as reader:
                with self.assertRaises(ValueError):
                    audit(Path("."), Path("."), registry)
                reader.assert_not_called()

    def test_registry_lookup_metadata_precedes_archive_access(self):
        family = REGISTRY["families"][0]
        bad = []
        for key, values in (("opcode", (None, "c0", [], ["C0"], ["zz"], ["c0", "c0"], [True])),
                            ("groups", (None, "4", [], [True], [4.0], [-1], [8], [4, 4]))):
            bad.extend(dict(REGISTRY, families=[dict(family, **{key: value})]) for value in values)
            bad.append(dict(REGISTRY, families=[{k: v for k, v in family.items() if k != key}]))
        for value in (None, "", " ", True, []):
            bad.append(dict(REGISTRY, source_license=value))
        for registry in bad:
            with self.subTest(registry=registry), patch("tools.factory_intake.read") as reader:
                with self.assertRaisesRegex(ValueError, "registry (opcode|groups|source license)"):
                    audit(Path("."), Path("."), registry)
                reader.assert_not_called()

    def test_registry_scope_precedes_archive_access(self):
        family = REGISTRY["families"][0]
        for value in (None, "", " ", True, [], {}):
            with self.subTest(value=value), patch("tools.factory_intake.read") as reader:
                with self.assertRaisesRegex(ValueError, "registry family scope"):
                    audit(Path("."), Path("."), dict(REGISTRY, families=[dict(family, scope=value)]))
                reader.assert_not_called()
        with patch("tools.factory_intake.read") as reader:
            with self.assertRaisesRegex(ValueError, "registry family scope"):
                audit(Path("."), Path("."), dict(REGISTRY, families=[{k: v for k, v in family.items() if k != "scope"}]))
            reader.assert_not_called()

    def test_shift_registry_metadata_precedes_archive_access(self):
        family = REGISTRY["families"][0]
        bad = [dict(family, receipt="../shift.json"), dict(family, receipt=None),
               dict(family, templates=True), dict(family, templates=0),
               dict(family, logical_sha256="invalid"), dict(family, receipt_sha256="invalid")]
        for key in ("receipt", "templates", "logical_sha256", "receipt_sha256"):
            bad.append({k: v for k, v in family.items() if k != key})
        for rule in bad:
            with self.subTest(rule=rule), patch("tools.factory_intake.read") as reader:
                with self.assertRaisesRegex(ValueError, "receipt filename|shift template count|shift proof identity|shift receipt hash identity|incomplete shift registry metadata"):
                    audit(Path("."), Path("."), dict(REGISTRY, families=[rule]))
                reader.assert_not_called()

    def test_verified_coverage_reads_same_bytes_once(self):
        from tools.factory_intake import read_verified
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "coverage.json"
            original = b'{"qualified": 1}'
            replacement = b'{"qualified": 2}'
            digest = hashlib.sha256(original).hexdigest()
            path.write_bytes(original)
            from tools.factory_intake import read_json_bytes
            def read_and_replace(target):
                data = read_json_bytes(target)
                path.write_bytes(replacement)
                return data
            with patch("tools.factory_intake.read_json_bytes", side_effect=read_and_replace) as reader:
                self.assertEqual(read_verified(path, digest), {"qualified": 1})
                reader.assert_called_once_with(path)
            with self.assertRaisesRegex(ValueError, "coverage hash"):
                read_verified(path, digest)
            malformed = b'{"x":1,"x":2}'
            path.write_bytes(malformed)
            with self.assertRaisesRegex(ValueError, "duplicate JSON key"):
                read_verified(path, hashlib.sha256(malformed).hexdigest())

    def test_manifest_shape_before_bundle_access(self):
        root = Path(".")
        manifest = {k: REGISTRY[k] for k in ("source_commit", "source_tree", "bundle_sha256", "source_license")}
        manifest.update(kind="immutable_factory_archive_not_runtime",
                        coverage={"qualified": 0, "catalog": 0, "remaining": 0},
                        source_history_commits=1)
        invalid = [None, [], "", {}, dict(manifest, coverage=None),
                   dict(manifest, coverage=[]), dict(manifest, coverage={}),
                   dict(manifest, source_history_commits=True)]
        for key in manifest:
            invalid.append({k: v for k, v in manifest.items() if k != key})
        for receipt in invalid:
            with self.subTest(receipt=receipt), patch("tools.factory_intake.read", return_value=receipt), \
                 patch("tools.factory_intake.sha") as digest, patch("tools.factory_intake.subprocess.run") as run:
                with self.assertRaises(ValueError):
                    audit(root, root, REGISTRY)
                digest.assert_not_called()
                run.assert_not_called()

    def test_source_history_budget_precedes_bundle_access(self):
        manifest = {k: REGISTRY[k] for k in ("source_commit", "source_tree", "bundle_sha256", "source_license")}
        manifest.update(kind="immutable_factory_archive_not_runtime",
                        coverage={"qualified": 0, "catalog": 0, "remaining": 0},
                        source_history_commits=4097)
        with patch("tools.factory_intake.read", return_value=manifest), \
             patch("tools.factory_intake.read_verified") as coverage:
            with self.assertRaisesRegex(ValueError, "source history budget"):
                audit(Path("."), Path("."), REGISTRY)
            coverage.assert_not_called()

    def test_manifest_partition_counts_before_bundle_access(self):
        manifest = {k: REGISTRY[k] for k in ("source_commit", "source_tree", "bundle_sha256", "source_license")}
        manifest.update(kind="immutable_factory_archive_not_runtime", source_history_commits=1)
        for counts in ((1, 0, 0), (1, 3, 1), (2, 1, 1)):
            receipt = dict(manifest, coverage=dict(zip(("qualified", "catalog", "remaining"), counts)))
            with self.subTest(counts=counts), patch("tools.factory_intake.read", return_value=receipt), \
                 patch("tools.factory_intake.sha") as digest:
                with self.assertRaisesRegex(ValueError, "manifest coverage partition"):
                    audit(Path("."), Path("."), REGISTRY)
                digest.assert_not_called()

    def test_exact_manifest_integer_counts(self):
        registry = {"schema": 1, "source_commit": "a" * 40, "source_tree": "b" * 40,
                    "bundle_sha256": "c" * 64, "source_license": "GPL", "coverage_sha256": "c" * 64,
                    "archive_commit": "d" * 40, "families": []}
        cov = {"schema": 1, "scope": "bounded_helper_evidence_not_guest_isa_or_runtime_coverage",
               "catalog_helpers": 1, "qualified_names": 0, "remaining_count": 1,
               "qualified": {}, "remaining": ["helper"], "evidence": []}
        manifest = {k: registry[k] for k in ("source_commit", "source_tree", "bundle_sha256", "source_license")}
        manifest.update(kind="immutable_factory_archive_not_runtime",
                        coverage={"qualified": 0, "catalog": 1, "remaining": 1},
                        source_history_commits=1)

        def run(reg, receipt):
            with patch("tools.factory_intake.read", return_value=receipt), patch("tools.factory_intake.read_verified", return_value=cov), \
                 patch("tools.factory_intake.sha", return_value="c" * 64), \
                 patch("tools.factory_intake.snapshot_bundle"), patch("tools.factory_intake.git", side_effect=["", "", "commit", "b" * 40, "1"]), \
                 patch("tools.factory_intake.subprocess.run"), \
                 patch("tools.factory_intake.source_tree_bytes", return_value=b"100644 blob " + b"a" * 40 + b"\tfile\0"):
                return audit(Path("."), Path("."), reg)

        self.assertEqual(run(registry, manifest)["admitted"], 0)
        for wrong in (True, 1.0):
            with self.subTest(registry_schema=wrong), self.assertRaises(ValueError):
                run(dict(registry, schema=wrong), manifest)
            with self.subTest(history=wrong), self.assertRaises(ValueError):
                run(registry, dict(manifest, source_history_commits=wrong))
        for key, value in manifest["coverage"].items():
            for wrong in (bool(value), float(value)):
                bad = copy.deepcopy(manifest)
                bad["coverage"][key] = wrong
                with self.subTest(key=key, value=wrong), self.assertRaises(ValueError):
                    run(registry, bad)


    def test_shift_receipt_exact_scope_types(self):
        registry = {"schema": 1, "source_commit": "a" * 40, "source_tree": "b" * 40,
                    "bundle_sha256": "c" * 64, "source_license": "GPL", "coverage_sha256": "c" * 64,
                    "archive_commit": "d" * 40, "families": [{"id": "shift", "candidate_prs": [], "opcode": ["c1"], "groups": [4],
                    "receipt": "shift.json", "templates": 1, "logical_sha256": "d" * 64, "receipt_sha256": "e" * 64,
                    "admission": "blocked", "scope": "fixture"}]}
        cov = {"schema": 1, "scope": "bounded_helper_evidence_not_guest_isa_or_runtime_coverage",
               "catalog_helpers": 0, "qualified_names": 0, "remaining_count": 0,
               "qualified": {}, "remaining": [], "evidence": []}
        receipt = {k: registry[k] for k in ("source_commit", "source_tree", "bundle_sha256", "source_license")}
        receipt.update(kind="immutable_factory_archive_not_runtime",
                       coverage={"qualified": 0, "catalog": 0, "remaining": 0}, source_history_commits=1)
        proof = {"metadata": {"counts": {"model_proven": 1}, "logical_sha256": "d" * 64,
                              "usir_semantics_sha256": "c" * 64, "native_emitter_sha256": "c" * 64}, "blocked": []}
        def run(reg, candidate):
            with patch("tools.factory_intake.read", return_value=receipt), patch("tools.factory_intake.read_verified", side_effect=[cov, candidate]), patch("tools.factory_intake.sha", return_value="c" * 64), patch("tools.factory_intake.snapshot_bundle"), patch("tools.factory_intake.git", side_effect=["", "", "commit", "b" * 40, "1"]), patch("tools.factory_intake.subprocess.run"), patch("tools.factory_intake.source_tree_bytes", return_value=b"100644 blob " + b"a" * 40 + b"\tfile\0"):
                return audit(Path("."), Path("."), reg)
        self.assertEqual(run(registry, proof)["admitted"], 0)
        # Validate both factory digests before touching either runtime backend.
        for key in ("usir_semantics_sha256", "native_emitter_sha256"):
            for value in (None, True, "z" * 64):
                bad = copy.deepcopy(proof)
                bad["metadata"][key] = value
                with self.subTest(backend=key, value=value), \
                     patch("tools.factory_intake.read", return_value=receipt), patch("tools.factory_intake.read_verified", side_effect=[cov, bad]), \
                     patch("tools.factory_intake.sha", return_value="c" * 64) as digest, \
                     patch("tools.factory_intake.snapshot_bundle"), patch("tools.factory_intake.git", side_effect=["", "", "commit", "b" * 40, "1"]), \
                     patch("tools.factory_intake.subprocess.run"), \
                     patch("tools.factory_intake.source_tree_bytes", return_value=b"100644 blob " + b"a" * 40 + b"\tfile\0"):
                    with self.assertRaisesRegex(ValueError, "invalid shift backend digest"):
                        audit(Path("."), Path("."), registry)
                    self.assertEqual([call.args[0].name for call in digest.call_args_list],
                                     ["factory-r112.bundle"])

        for bad in (None, [], {}, {"metadata": None, "blocked": []},
                    {"metadata": {}, "blocked": []}, {"metadata": proof["metadata"]}):
            with self.subTest(proof=bad), self.assertRaises(ValueError):
                run(registry, bad)
        for key in ("logical_sha256", "usir_semantics_sha256", "native_emitter_sha256"):
            for value in (None, True, "", "z" * 64, "A" * 64, "a" * 63):
                bad = copy.deepcopy(proof)
                bad["metadata"][key] = value
                reg = copy.deepcopy(registry)
                if key == "logical_sha256":
                    reg["families"][0][key] = value
                with self.subTest(digest=key, value=value), self.assertRaises(ValueError):
                    run(reg, bad)
        for value in (True, 1.0, "1", 0):
            bad = copy.deepcopy(proof)
            bad["metadata"]["counts"]["model_proven"] = value
            with self.subTest(value=value), self.assertRaises(ValueError):
                run(registry, bad)
        for value in (None, False, 0, "", {}, ["blocked"]):
            with self.subTest(blocked=value), self.assertRaises(ValueError):
                run(registry, dict(proof, blocked=value))
        for value in ("../shift.json", "/shift.json", "sub/shift.json",
                      "sub\\shift.json", ".", "", None, True):
            bad = copy.deepcopy(registry)
            bad["families"][0]["receipt"] = value
            with self.subTest(receipt=value), self.assertRaisesRegex(ValueError, "receipt filename"):
                run(bad, proof)
        for value in (True, 1.0, 0):
            bad = copy.deepcopy(registry)
            bad["families"][0]["templates"] = value
            with self.subTest(templates=value), self.assertRaises(ValueError):
                run(bad, proof)


class ArtifactLookup(unittest.TestCase):
    def test_invalid_artifact_query_precedes_archive_access(self):
        for name in ("", "../shift.c", "/source/shift.c", "source//shift.c",
                     "source/./shift.c", "source/shift.c\x00", 42, []):
            with self.subTest(name=name), patch("tools.factory_intake.read") as reader:
                with self.assertRaisesRegex(ValueError, "invalid artifact query"):
                    audit(Path("."), Path("."), REGISTRY, artifact=name)
                reader.assert_not_called()
            with self.subTest(lookup=name), self.assertRaisesRegex(ValueError, "invalid artifact query"):
                lookup_artifact(name, [])

    def test_invalid_cli_queries_precede_registry_access(self):
        from tools.factory_intake import main
        for flag, value in (("--helper", "../bad"), ("--helper", " "),
                            ("--artifact", "../bad"), ("--artifact", "/bad")):
            with self.subTest(flag=flag, value=value), patch("sys.argv", ["factory_intake", "--archive", "missing", flag, value]), patch("tools.factory_intake.read") as reader:
                with self.assertRaises(SystemExit) as exc:
                    main()
                self.assertEqual(exc.exception.code, 2)
                reader.assert_not_called()

    def test_exact_paths_and_basenames(self):
        paths = ["source/x64_uied_shift.h", "other/x64_uied_shift.h", "source/shift.c"]
        result = lookup_artifact("x64_uied_shift.h", paths)
        self.assertEqual([r["path"] for r in result],
                         ["other/x64_uied_shift.h", "source/x64_uied_shift.h"])
        self.assertTrue(all(not r["runtime_admitted"] for r in result))
        self.assertEqual(len(lookup_artifact("source/x64_uied_shift.h", paths)), 1)
        self.assertEqual(lookup_artifact("shift", paths), [])
        for bad in ("", "../shift.c", "/source/shift.c", "source//shift.c"):
            with self.assertRaises(ValueError):
                lookup_artifact(bad, paths)


class RealBundleIsolation(unittest.TestCase):
    def test_audit_ignores_inherited_git_repository_and_config(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / "source"
            archive = root / "archive"
            archive.mkdir()
            clean = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            clean.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull)
            def git(*args):
                return subprocess.check_output(["git", *map(str,args)], env=clean,
                                               text=True).strip()
            git("init", "-q", "--template=", "--object-format=sha1", source)
            (source / "tracked").write_text("fixture", encoding="utf-8")
            git("-C", source, "add", "tracked")
            (source / "alias").symlink_to("tracked")
            git("-C", source, "add", "alias")
            git("-C", source, "update-index", "--add", "--cacheinfo",
                "160000," + "a" * 40 + ",external")

            git("-C", source, "-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                "commit", "-qm", "fixture")
            commit = git("-C", source, "rev-parse", "HEAD")
            tree = git("-C", source, "rev-parse", "HEAD^{tree}")
            bundle = archive / "factory-r112.bundle"
            git("-C", source, "bundle", "create", bundle, "HEAD")
            coverage = {"schema": 1, "scope": "bounded_helper_evidence_not_guest_isa_or_runtime_coverage",
                        "catalog_helpers": 0, "qualified_names": 0, "remaining_count": 0,
                        "qualified": {}, "remaining": [], "evidence": []}
            (archive / "coverage.json").write_text(json.dumps(coverage), encoding="utf-8")
            digest = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
            registry = {"schema": 1, "source_commit": commit, "source_tree": tree,
                        "archive_commit": commit, "bundle_sha256": digest(bundle),
                        "coverage_sha256": digest(archive / "coverage.json"),
                        "source_license": "GPL", "families": []}
            manifest = {k: registry[k] for k in ("source_commit", "source_tree", "bundle_sha256", "source_license")}
            manifest.update(kind="immutable_factory_archive_not_runtime", source_history_commits=1,
                            coverage={"qualified": 0, "catalog": 0, "remaining": 0})
            (archive / "manifest.json").write_text(json.dumps(manifest), encoding="utf-8")
            # A short declaration must not permit arbitrarily long history traversal.
            from tools import factory_intake
            with patch("tools.factory_intake.git", wraps=factory_intake.git) as commands:
                audit(root, archive, registry)
                self.assertTrue(any(call.args[1:4] == ("rev-list", "--count", "--max-count=2")
                                    for call in commands.call_args_list))
            # Tree inventory expansion is bounded independently of bundle bytes.
            with patch("tools.factory_intake.MAX_SOURCE_TREE_ENTRIES", 2):
                with self.assertRaisesRegex(ValueError, "source tree entry budget"):
                    audit(root, archive, registry)
            with patch("tools.factory_intake.MAX_SOURCE_TREE_ENTRIES", 3):
                self.assertEqual(audit(root, archive, registry)["source_inventory"]["paths"], 3)
            # A small compressed tree can still expand into a large byte stream.
            tree_bytes = subprocess.check_output(
                ["git", "-C", str(source), "ls-tree", "-r", "-z", commit], env=clean)
            with patch("tools.factory_intake.MAX_SOURCE_TREE_BYTES", len(tree_bytes) - 1):
                with self.assertRaisesRegex(ValueError, "source tree byte budget"):
                    audit(root, archive, registry)
            with patch("tools.factory_intake.MAX_SOURCE_TREE_BYTES", len(tree_bytes)):
                self.assertEqual(audit(root, archive, registry)["source_inventory"]["paths"], 3)
            # An oversized archive must fail before any Git invocation.
            with patch("tools.factory_intake.MAX_BUNDLE_BYTES", bundle.stat().st_size - 1), \
                 patch("tools.factory_intake.subprocess.run") as runner:
                with self.assertRaisesRegex(ValueError, "bundle size"):
                    audit(root, archive, registry)
                runner.assert_not_called()
            bad = root / "bad-config"
            bad.write_text("[invalid", encoding="utf-8")
            cases = ({}, {"GIT_CONFIG_GLOBAL": str(bad)},
                     {"GIT_DIR": str(root / "unrelated.git"), "GIT_WORK_TREE": str(source)},
                     {"GIT_CONFIG_COUNT": "1", "GIT_CONFIG_KEY_0": "invalid",
                      "GIT_CONFIG_VALUE_0": "true"},
                     {"GIT_TEMPLATE_DIR": str(root / "missing-template")},
                     {"GIT_OBJECT_DIRECTORY": str(root / "other-objects")})
            for env in cases:
                with self.subTest(env=env), patch.dict(os.environ, env):
                    report = audit(root, archive, registry, artifact="tracked")
                    self.assertEqual(report["artifact_matches"], [
                        {"path": "tracked", "status": "source_candidate_only", "runtime_admitted": False}])
                    self.assertEqual(report["admitted"], 0)
                    self.assertFalse((root / "unrelated.git").exists())
                    self.assertFalse((root / "other-objects").exists())
                    self.assertEqual(git("-C", source, "rev-parse", "HEAD"), commit)
                    self.assertEqual(bad.read_text(encoding="utf-8"), "[invalid")


            # A tracked symlink contains a target name, and a gitlink only
            # contains a commit reference. Neither is an archived source file.
            for name in ("alias", "external"):
                with self.subTest(non_file=name):
                    report = audit(root, archive, registry, artifact=name)
                    self.assertEqual(report["artifact_matches"], [])
                    self.assertEqual(report["source_inventory"]["paths"], 3)
                    self.assertEqual(report["source_inventory"]["regular_source_files"], 1)
                    self.assertEqual(report["source_inventory"]["non_regular_entries"], 2)
                    self.assertEqual(report["admitted"], 0)

            # The logical proof identity alone cannot authenticate backend hashes.
            proof = {"metadata": {"counts": {"model_proven": 1},
                                  "logical_sha256": "d" * 64,
                                  "usir_semantics_sha256": "a" * 64,
                                  "native_emitter_sha256": "b" * 64}, "blocked": []}
            proof_path = archive / "shift.json"
            proof_path.write_text(json.dumps(proof), encoding="utf-8")
            (source / "usir.c").write_text("runtime USIR")
            (source / "aarch64_emit.c").write_text("runtime emitter")
            with_proof = dict(registry, families=[{"id": "shift", "opcode": ["c1"], "groups": [4],
                "candidate_prs": [], "admission": "blocked", "scope": "fixture", "receipt": "shift.json",
                "templates": 1, "logical_sha256": "d" * 64, "receipt_sha256": digest(proof_path)}])
            # Runtime backend sources must not be hashed without a read bound.
            with patch("tools.factory_intake.MAX_BACKEND_BYTES", 4):
                with self.assertRaisesRegex(ValueError, "backend size"):
                    audit(root, archive, with_proof)
            self.assertFalse(audit(root, archive, with_proof)["families"][0]["backend_hashes"]["source/usir.c"]["exact"])
            # A report must use one observed runtime hash per backend, even
            # if two candidate families refer to it and the working tree changes.
            two_rules = dict(with_proof, families=[with_proof["families"][0],
                dict(with_proof["families"][0], id="shift-other")])
            # Shared proof files must be read and verified only once per
            # report; retain no large parsed proof objects between families.
            with patch("tools.factory_intake.read_verified", wraps=read_verified) as reader:
                report = audit(root, archive, two_rules)
            self.assertEqual([call.args[0].name for call in reader.call_args_list],
                             ["coverage.json", "shift.json"])
            self.assertEqual(len(report["families"]), 2)
            self.assertEqual(report["admitted"], 0)
            from tools.factory_intake import backend_sha as real_backend_sha
            first_hash = digest(source / "usir.c")
            def replace_backend_after_hash(path):
                result = real_backend_sha(path)
                if path.name == "usir.c":
                    path.write_text("changed runtime USIR")
                return result
            try:
                with patch("tools.factory_intake.backend_sha", side_effect=replace_backend_after_hash) as hashed:
                    report = audit(root, archive, two_rules)
                self.assertEqual([f["backend_hashes"]["source/usir.c"]["runtime"]
                                  for f in report["families"]], [first_hash, first_hash])
                self.assertEqual(hashed.call_count, 2)
                self.assertEqual(report["admitted"], 0)
            finally:
                (source / "usir.c").write_text("runtime USIR")
            proof["metadata"]["usir_semantics_sha256"] = digest(source / "usir.c")
            proof_path.write_text(json.dumps(proof), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "shift receipt hash"):
                audit(root, archive, with_proof)

            # Simulate Git whose default object format is SHA-256. The
            # registry pins SHA-1 identities, so intake must select SHA-1
            # explicitly rather than relying on the installed Git default.
            real_run = subprocess.run
            def sha256_default(args, *pos, **kwargs):
                if list(args[:2]) == ["git", "init"] and not any(
                        arg.startswith("--object-format=") for arg in args):
                    args = [*args[:2], "--object-format=sha256", *args[2:]]
                return real_run(args, *pos, **kwargs)
            with patch("tools.factory_intake.subprocess.run", side_effect=sha256_default):
                report = audit(root, archive, registry, artifact="tracked")
            self.assertEqual(report["artifact_matches"][0]["path"], "tracked")
            self.assertEqual(report["admitted"], 0)

            # A tag may peel to the expected tree and history but is not a commit.
            git("-C", source, "-c", "user.name=Fixture", "-c",
                "user.email=fixture@example.invalid", "tag", "-am", "fixture", "intake-tag")
            tag = git("-C", source, "rev-parse", "intake-tag")
            original_bundle = bundle.read_bytes()
            original_manifest = (archive / "manifest.json").read_bytes()
            try:
                git("-C", source, "bundle", "create", bundle, "HEAD", "intake-tag")
                tagged = dict(registry, source_commit=tag, bundle_sha256=digest(bundle))
                (archive / "manifest.json").write_text(json.dumps(dict(
                    manifest, source_commit=tag, bundle_sha256=tagged["bundle_sha256"])),
                    encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "source identity is not a commit"):
                    audit(root, archive, tagged)
            finally:
                bundle.write_bytes(original_bundle)
                (archive / "manifest.json").write_bytes(original_manifest)

            # A successful digest must authenticate the bytes Git actually sees.
            from tools.factory_intake import sha as real_sha
            original = bundle.read_bytes()
            def replace_after_hash(path):
                result = real_sha(path)
                if path.name == bundle.name:
                    bundle.write_bytes(b"changed after digest")
                return result
            try:
                with patch("tools.factory_intake.sha", side_effect=replace_after_hash):
                    report = audit(root, archive, registry, artifact="tracked")
                self.assertEqual(report["artifact_matches"][0]["path"], "tracked")
                self.assertEqual(bundle.read_bytes(), b"changed after digest")
            finally:
                bundle.write_bytes(original)
