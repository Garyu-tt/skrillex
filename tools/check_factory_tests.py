# SPDX-License-Identifier: GPL-2.0-or-later
"""Run factory-intake tests and reject incomplete or misleading discovery."""
import collections
import io
import os
import subprocess
import tempfile
from pathlib import Path
import sys
import unittest

REQUIRED = (
    "test_factory_intake.IntakeLookup.test_git_operations_are_bounded_and_timeout_is_diagnostic",
    "test_factory_intake.IntakeLookup.test_current_blocker",
    "test_factory_intake.IntakeLookup.test_json_evidence_size_limit",
    "test_factory_intake.IntakeLookup.test_bundle_snapshot_size_limit",
    "test_factory_intake.IntakeLookup.test_nonregular_evidence_rejected",
    "test_factory_intake.IntakeLookup.test_hash_evidence_size_limit",
    "test_factory_intake.IntakeLookup.test_backend_requires_regular_source_not_symlink",
    "test_factory_intake.IntakeLookup.test_backend_directory_swap_does_not_hash_unrelated_file",
    "test_factory_intake.IntakeLookup.test_backend_regular_file_replacement_before_open",
    "test_factory_intake.IntakeLookup.test_regular_evidence_replacement_before_open",
    "test_factory_intake.IntakeLookup.test_evidence_mutation_during_read_is_rejected",
    "test_factory_intake.IntakeLookup.test_deep_json_evidence_is_diagnostic",
    "test_factory_intake.IntakeLookup.test_cli_evidence_errors_are_diagnostic",
    "test_factory_intake.IntakeLookup.test_invalid_opcode_query_precedes_archive_access",
    "test_factory_intake.IntakeLookup.test_registry_family_count_budget_precedes_archive_access",
    "test_factory_intake.IntakeLookup.test_registry_unsupported_opcode_precedes_archive_access",
    "test_factory_intake.IntakeLookup.test_registry_unsupported_shift_groups_precede_archive_access",
    "test_factory_intake.IntakeLookup.test_registry_candidate_pr_budget_precedes_archive_access",
    "test_factory_intake.IntakeLookup.test_conflicting_receipt_hashes_precede_archive_access",
    "test_factory_intake.IntakeLookup.test_conflicting_receipt_scope_precedes_archive_access",
    "test_factory_intake.IntakeLookup.test_registry_schema_type",
    "test_factory_intake.ManifestTypes.test_exact_manifest_integer_counts",
    "test_factory_intake.ManifestTypes.test_shift_receipt_exact_scope_types",
    "test_factory_intake.IntakeLookup.test_register_shift",
    "test_factory_intake.IntakeLookup.test_rejected",
    "test_factory_intake.HelperIndex.test_exact_lookup",
    "test_factory_intake.HelperIndex.test_invalid_helper_query_precedes_archive_access",
    "test_factory_intake.HelperIndex.test_invalid_catalog",
    "test_factory_intake.HelperIndex.test_evidence_count_cannot_exceed_qualified_helpers",
    "test_factory_intake.HelperIndex.test_helper_symbols_require_identifier_start",
    "test_factory_intake.HelperIndex.test_invalid_evidence",
    "test_factory_intake.ArtifactLookup.test_exact_paths_and_basenames",
    "test_factory_intake.ArtifactLookup.test_invalid_artifact_query_precedes_archive_access",
    "test_factory_intake.ArtifactLookup.test_invalid_cli_queries_precede_registry_access",
    "test_factory_intake.HelperIndex.test_evidence_container_types",
    "test_factory_intake.HelperIndex.test_missing_required_evidence_fields",
    "test_factory_intake.ManifestTypes.test_manifest_shape_before_bundle_access",
    "test_factory_intake.ManifestTypes.test_verified_coverage_reads_same_bytes_once",
    "test_factory_intake.RealBundleIsolation.test_audit_ignores_inherited_git_repository_and_config",
    "test_factory_intake.ManifestTypes.test_manifest_partition_counts_before_bundle_access",
    "test_factory_intake.ManifestTypes.test_registry_family_shape_before_archive_access",
    "test_factory_intake.ManifestTypes.test_registry_requires_exact_hash_identities_before_archive_access",
    "test_factory_intake.ManifestTypes.test_shift_registry_metadata_precedes_archive_access",
    "test_factory_intake.ManifestTypes.test_registry_lookup_metadata_precedes_archive_access",
    "test_factory_intake.ManifestTypes.test_registry_scope_precedes_archive_access",
)


def discovered_tests(group):
    for test in group:
        if isinstance(test, unittest.TestSuite):
            yield from discovered_tests(test)
        else:
            yield test


class RecordingResult(unittest.TextTestResult):
    """Record the identities actually started by unittest, not just the count."""

    def __init__(self, *args, expected_objects, **kwargs):
        super().__init__(*args, **kwargs)
        self.expected_objects = expected_objects
        self.started_ids = []
        self.successful_ids = []
        self.stopped_ids = []
        self.lifecycle = {}
        self.invalid_lifecycle = False
        self.active_id = None

    def advance(self, test, previous, current):
        identity = test.id()
        if (self.expected_objects.get(identity) is not test
                or self.lifecycle.get(identity) != previous):
            self.invalid_lifecycle = True
        self.lifecycle[identity] = current

    def startTest(self, test):
        if self.active_id is not None:
            self.invalid_lifecycle = True
        self.active_id = test.id()
        self.advance(test, None, "started")
        self.started_ids.append(test.id())
        super().startTest(test)

    def stopTest(self, test):
        if self.active_id != test.id():
            self.invalid_lifecycle = True
        self.active_id = None
        self.advance(test, "successful", "stopped")
        self.stopped_ids.append(test.id())
        super().stopTest(test)

    def addSuccess(self, test):
        if self.active_id != test.id():
            self.invalid_lifecycle = True
        self.advance(test, "started", "successful")
        self.successful_ids.append(test.id())
        super().addSuccess(test)


def run_complete(suite, required, stream=None):
    tests = list(discovered_tests(suite))
    # Factory discovery is expected to yield actual unittest TestCase instances,
    # not arbitrary callables that can synthesize result callbacks.
    if any(not isinstance(test, unittest.TestCase) for test in tests):
        raise ValueError("factory intake: non-TestCase discovered")
    ids = [test.id() for test in tests]
    expected = suite.countTestCases()
    if type(expected) is not int or expected != len(ids):
        raise ValueError("factory intake: inconsistent discovery count")
    # Keep the manifest as a sequence so duplicate entries are detectable.
    required = tuple(required)
    if (not required
            or any(not isinstance(identity, str) or not identity.strip() for identity in required)
            or len(required) != len(set(required))):
        raise ValueError("factory intake: invalid required test IDs")
    if not ids or any(not isinstance(identity, str) or not identity.strip() for identity in ids):
        raise ValueError("factory intake: empty discovery or invalid test IDs")
    counts = collections.Counter(ids)
    missing = sorted(set(required) - counts.keys())
    duplicates = sorted(identity for identity, count in counts.items() if count != 1)
    if missing or duplicates:
        raise ValueError(f"factory intake: missing required test IDs={missing}; duplicate test IDs={duplicates}")
    # Keep the discovered objects alive; matching IDs alone cannot prove
    # that a suite ran the same test instances it advertised.
    expected_objects = dict(zip(ids, tests))
    result = unittest.TextTestRunner(
        stream=stream, verbosity=2,
        resultclass=lambda *args: RecordingResult(*args, expected_objects=expected_objects),
    ).run(suite)
    if (result.invalid_lifecycle or not result.wasSuccessful() or result.testsRun != expected
            or collections.Counter(result.started_ids) != collections.Counter(ids)
            or collections.Counter(result.stopped_ids) != collections.Counter(ids)
            or collections.Counter(result.successful_ids) != collections.Counter(ids)
            or result.skipped or result.expectedFailures):
        raise ValueError("factory intake: incomplete or unsuccessful test run")
    return result


class GuardTests(unittest.TestCase):
    def test_invalid_discovery_identities(self):
        class Fixture(unittest.TestCase):
            def test_pass(self):
                pass

        class BlankIdentity(Fixture):
            def id(self):
                return " "

        test = Fixture("test_pass")
        for suite, required in (
            (unittest.TestSuite([test]), set()),
            (unittest.TestSuite([test, BlankIdentity("test_pass")]), {test.id()}),
        ):
            with self.subTest(required=required), self.assertRaises(ValueError):
                run_complete(suite, required, io.StringIO())

    def test_duplicate_required_manifest(self):
        class Fixture(unittest.TestCase):
            def test_required(self):
                self.fail("invalid manifest must not execute")
        test = Fixture("test_required")
        with self.assertRaisesRegex(ValueError, "invalid required test IDs"):
            run_complete(unittest.TestSuite([test]), (test.id(), test.id()), io.StringIO())
        self.assertEqual(len(REQUIRED), len(set(REQUIRED)))

    def test_discovery_diagnostics(self):
        class Fixture(unittest.TestCase):
            def test_first(self):
                self.fail("invalid discovery must not execute")

            def test_second(self):
                self.fail("invalid discovery must not execute")

        first = Fixture("test_first")
        second = Fixture("test_second")
        with self.assertRaisesRegex(ValueError, "missing required test IDs=.*test_second"):
            run_complete(unittest.TestSuite([first]), {first.id(), second.id()}, io.StringIO())
        with self.assertRaisesRegex(ValueError, "duplicate test IDs=.*test_first"):
            run_complete(unittest.TestSuite([first, first]), {first.id()}, io.StringIO())
        with self.assertRaisesRegex(ValueError, "invalid required test IDs"):
            run_complete(unittest.TestSuite([first]), {first.id(), 1}, io.StringIO())

    def test_cli_missing_discovery_fails_closed(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            script = root / "tools" / "check_factory_tests.py"
            script.parent.mkdir()
            script.write_bytes(Path(__file__).read_bytes())
            tests = root / "tests" / "factory"
            tests.mkdir(parents=True)
            fixture = tests / "test_factory_intake.py"
            fixture.write_text("import unittest\nclass Other(unittest.TestCase):\n    def test_other(self):\n        pass\n", encoding="utf-8")
            result = subprocess.run([sys.executable, str(script)], cwd=root,
                                    capture_output=True, text=True, timeout=30)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("missing required test IDs", result.stderr)
            self.assertIn("test_factory_intake.IntakeLookup.test_current_blocker", result.stderr)

    def test_cli_from_other_directory(self):
        with tempfile.TemporaryDirectory() as tmp:
            result = subprocess.run(
                [sys.executable, str(Path(__file__).resolve())],
                cwd=tmp, capture_output=True, text=True, timeout=30,
            )
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_inconsistent_discovery_count(self):
        class Fixture(unittest.TestCase):
            def test_required(self):
                self.fail("must not execute inconsistent discovery")

        class WrongCountSuite(unittest.TestSuite):
            def countTestCases(self):
                return 2

        test = Fixture("test_required")
        with self.assertRaisesRegex(ValueError, "discovery count"):
            run_complete(WrongCountSuite([test]), {test.id()}, io.StringIO())

    def test_same_count_wrong_identity(self):
        class Fixture(unittest.TestCase):
            def test_required(self):
                pass

            def test_other(self):
                pass

        class SubstitutingSuite(unittest.TestSuite):
            def run(self, result, debug=False):
                return unittest.TestSuite([Fixture("test_other")]).run(result, debug)

        required = {Fixture("test_required").id()}
        suite = SubstitutingSuite([Fixture("test_required")])
        with self.assertRaises(ValueError):
            run_complete(suite, required, io.StringIO())

    def test_non_testcase_discovery_rejected(self):
        class Impostor:
            def id(self):
                return "required.fake"

            def countTestCases(self):
                return 1

            def __call__(self, result):
                result.startTest(self)
                result.addSuccess(self)
                result.stopTest(self)

            def shortDescription(self):
                return None

        impostor = Impostor()
        with self.assertRaisesRegex(ValueError, "non-TestCase"):
            run_complete(unittest.TestSuite([impostor]), (impostor.id(),), io.StringIO())

    def test_fixture_teardown_failure_rejected(self):
        class Fixture(unittest.TestCase):
            def test_required(self):
                pass

            @classmethod
            def tearDownClass(cls):
                raise RuntimeError("fixture teardown failed")

        test = Fixture("test_required")
        with self.assertRaisesRegex(ValueError, "incomplete or unsuccessful"):
            run_complete(unittest.TestSuite([test]), (test.id(),), io.StringIO())

    def test_same_id_different_test_object(self):
        class Fixture(unittest.TestCase):
            def test_required(self):
                pass

        discovered = Fixture("test_required")
        replacement = Fixture("test_required")
        self.assertEqual(discovered.id(), replacement.id())

        class SubstitutingSuite(unittest.TestSuite):
            def run(self, result, debug=False):
                return unittest.TestSuite([replacement]).run(result, debug)

        with self.assertRaisesRegex(ValueError, "incomplete or unsuccessful"):
            run_complete(SubstitutingSuite([discovered]), {discovered.id()}, io.StringIO())

    def test_started_without_success(self):
        class Fixture(unittest.TestCase):
            def test_required(self):
                pass

        class IncompleteSuite(unittest.TestSuite):
            def run(self, result, debug=False):
                test = next(iter(self))
                result.startTest(test)
                result.stopTest(test)
                return result

        test = Fixture("test_required")
        with self.assertRaises(ValueError):
            run_complete(IncompleteSuite([test]), {test.id()}, io.StringIO())

    def test_success_without_stop(self):
        class Fixture(unittest.TestCase):
            def test_required(self):
                pass

        class IncompleteSuite(unittest.TestSuite):
            def run(self, result, debug=False):
                test = next(iter(self))
                result.startTest(test)
                result.addSuccess(test)
                return result

        test = Fixture("test_required")
        with self.assertRaises(ValueError):
            run_complete(IncompleteSuite([test]), {test.id()}, io.StringIO())

    def test_out_of_order_lifecycle(self):
        class Fixture(unittest.TestCase):
            def test_required(self):
                pass

        class MisorderedSuite(unittest.TestSuite):
            def run(self, result, debug=False):
                test = next(iter(self))
                result.startTest(test)
                result.stopTest(test)
                result.addSuccess(test)
                return result

        test = Fixture("test_required")
        with self.assertRaises(ValueError):
            run_complete(MisorderedSuite([test]), {test.id()}, io.StringIO())

    def test_overlapping_lifecycles(self):
        class Fixture(unittest.TestCase):
            def test_first(self):
                pass

            def test_second(self):
                pass

        class OverlappingSuite(unittest.TestSuite):
            def run(self, result, debug=False):
                first, second = list(self)
                result.startTest(first)
                result.startTest(second)
                result.addSuccess(second)
                result.stopTest(second)
                result.addSuccess(first)
                result.stopTest(first)
                return result

        tests = [Fixture("test_first"), Fixture("test_second")]
        with self.assertRaises(ValueError):
            run_complete(OverlappingSuite(tests), {test.id() for test in tests}, io.StringIO())

    def test_valid_and_invalid(self):
        class Fixture(unittest.TestCase):
            def test_pass(self):
                pass

            @unittest.skip("fixture")
            def test_skip(self):
                pass

            @unittest.expectedFailure
            def test_expected_failure(self):
                self.fail("fixture")

            def test_fail(self):
                self.fail("fixture")

        required = {Fixture("test_pass").id()}
        def run(names):
            suite = unittest.TestSuite(Fixture(name) for name in names)
            return run_complete(suite, required, io.StringIO())

        self.assertEqual(run(["test_pass"]).testsRun, 1)
        for names in ([], ["test_skip"], ["test_pass", "test_pass"],
                      ["test_pass", "test_skip"], ["test_pass", "test_expected_failure"],
                      ["test_pass", "test_fail"]):
            with self.subTest(names=names), self.assertRaises(ValueError):
                run(names)


if __name__ == "__main__":
    if sys.argv[1:] == ["--self-test"]:
        unittest.main(argv=[sys.argv[0]])
    elif sys.argv[1:]:
        sys.exit("usage: check_factory_tests.py [--self-test]")
    else:
        try:
            # Direct script execution adds tools/, not the repository root,
            # to sys.path. The test module imports tools.factory_intake.
            root = Path(__file__).resolve().parents[1]
            if __package__ in (None, ""):
                sys.path.insert(0, str(root))
            # Test fixtures intentionally use repository-relative evidence paths.
            os.chdir(root)
            suite = unittest.defaultTestLoader.discover("tests/factory", pattern="test_factory_intake.py")
            run_complete(suite, REQUIRED)
        except ValueError as exc:
            sys.exit(str(exc))
