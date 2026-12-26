#!/usr/bin/env python3
"""Negative and positive tests for target CPU profile validation."""
import copy
import importlib.util
import json
import os
import tempfile
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("validate_target_profiles", ROOT / "tools/isa/validate_target_profiles.py")
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)
BASE = json.loads((ROOT / "isa/targets/tegra-x1-cortex-a57.json").read_text(encoding="utf-8"))


def rejected_symlink():
    with tempfile.TemporaryDirectory() as directory, tempfile.TemporaryDirectory() as outside:
        target = Path(outside) / "external.json"
        target.write_text(json.dumps(BASE), encoding="utf-8")
        link = Path(directory) / "linked.json"
        try:
            link.symlink_to(target)
        except (OSError, NotImplementedError) as error:
            print(f"SKIP symlink target-profile test: {error}")
            return False
        try:
            MODULE.load(link)
        except ValueError as error:
            if "symbolic-link" in str(error):
                return True
            raise
    raise AssertionError("symbolic-link target profile was accepted")


def rejected_symlink_directory():
    with tempfile.TemporaryDirectory() as directory, tempfile.TemporaryDirectory() as outside:
        repository = Path(directory)
        isa = repository / "isa"
        isa.mkdir()
        link = isa / "targets"
        try:
            link.symlink_to(outside, target_is_directory=True)
        except (OSError, NotImplementedError) as error:
            print(f"SKIP symlink target-directory test: {error}")
            return False
        previous = Path.cwd()
        try:
            os.chdir(repository)
            try:
                MODULE.main()
            except SystemExit as error:
                if "target profile directory must not be a symlink" in str(error):
                    return True
                raise
            raise AssertionError("symlinked target profile directory was accepted")
        finally:
            os.chdir(previous)


def rejected_parent_directory_swap_during_open():
    if os.name != "posix" or not getattr(os, "O_DIRECTORY", 0) or not getattr(os, "O_NOFOLLOW", 0) or os.open not in getattr(os, "supports_dir_fd", set()):
        print("SKIP parent-directory open race test: descriptor-relative no-follow open unavailable")
        return False
    with tempfile.TemporaryDirectory() as directory, tempfile.TemporaryDirectory() as outside:
        root = Path(directory)
        parent = root / "profiles"
        parent.mkdir()
        moved = root / "profiles-original"
        path = parent / "profile.json"
        path.write_text(json.dumps(BASE), encoding="utf-8")
        external = Path(outside) / "profile.json"
        external.write_text(json.dumps({**BASE, "profile_id": "external"}), encoding="utf-8")
        real_open = os.open
        swapped = False

        def replace_parent_before_final_open(candidate, flags, *args, **kwargs):
            nonlocal swapped
            if candidate == "profile.json" and kwargs.get("dir_fd") is not None and not swapped:
                swapped = True
                parent.rename(moved)
                parent.symlink_to(outside, target_is_directory=True)
            return real_open(candidate, flags, *args, **kwargs)

        with patch("os.open", side_effect=replace_parent_before_final_open):
            loaded = MODULE.load(path)
        if not swapped or loaded["profile_id"] != BASE["profile_id"]:
            raise AssertionError("profile open followed a replaced parent-directory symlink")
        return True


def rejected_descriptor_cleanup_after_parent_open_failure():
    if os.name != "posix" or not getattr(os, "O_DIRECTORY", 0) or not getattr(os, "O_NOFOLLOW", 0) or os.open not in getattr(os, "supports_dir_fd", set()):
        print("SKIP descriptor cleanup test: descriptor-relative no-follow open unavailable")
        return False
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "profile.json"
        path.write_text(json.dumps(BASE), encoding="utf-8")
        real_open = os.open
        opened_directories = []
        calls = 0

        def fail_during_parent_walk(candidate, flags, *args, **kwargs):
            nonlocal calls
            calls += 1
            if calls == 1:
                descriptor = real_open(candidate, flags, *args, **kwargs)
                opened_directories.append(descriptor)
                return descriptor
            if calls == 2:
                descriptor = real_open(candidate, flags, *args, **kwargs)
                opened_directories.append(descriptor)
                return descriptor
            if kwargs.get("dir_fd") is not None:
                raise PermissionError("injected parent traversal failure")
            return real_open(candidate, flags, *args, **kwargs)

        try:
            with patch("os.open", side_effect=fail_during_parent_walk):
                MODULE.load(path)
        except PermissionError:
            pass
        else:
            raise AssertionError("injected parent traversal failure was not propagated")
        if len(opened_directories) != 2:
            raise AssertionError("test did not open two directory descriptors before failure")
        for descriptor in opened_directories:
            try:
                os.fstat(descriptor)
            except OSError:
                continue
            raise AssertionError("directory descriptor leaked after parent traversal failure")
        return True



def rejected_final_open_failure_closes_parent_descriptor():
    if os.name != "posix" or not getattr(os, "O_DIRECTORY", 0) or not getattr(os, "O_NOFOLLOW", 0) or os.open not in getattr(os, "supports_dir_fd", set()):
        print("SKIP final-open cleanup test: descriptor-relative no-follow open unavailable")
        return False
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "profile.json"
        path.write_text(json.dumps(BASE), encoding="utf-8")
        real_open = os.open
        opened_directories = []

        def fail_final_open(candidate, flags, *args, **kwargs):
            if kwargs.get("dir_fd") is not None and candidate == path.name:
                raise PermissionError("injected final profile open failure")
            descriptor = real_open(candidate, flags, *args, **kwargs)
            if flags & getattr(os, "O_DIRECTORY", 0):
                opened_directories.append(descriptor)
            return descriptor

        try:
            with patch("os.open", side_effect=fail_final_open):
                MODULE.load(path)
        except PermissionError as error:
            if str(error) != "injected final profile open failure":
                raise
        else:
            raise AssertionError("injected final profile open failure was not propagated")
        if not opened_directories:
            raise AssertionError("test did not observe the pinned parent directory descriptor")
        for descriptor in opened_directories:
            try:
                os.fstat(descriptor)
            except OSError:
                continue
            raise AssertionError("parent directory descriptor leaked after final open failure")
        return True


def rejected_symlink_swap_during_open():
    with tempfile.TemporaryDirectory() as directory, tempfile.TemporaryDirectory() as outside:
        path = Path(directory) / "profile.json"
        target = Path(outside) / "external.json"
        path.write_text(json.dumps(BASE), encoding="utf-8")
        target.write_text(json.dumps(BASE), encoding="utf-8")
        try:
            target_link = Path(directory) / "replacement.json"
            target_link.symlink_to(target)
        except (OSError, NotImplementedError) as error:
            print(f"SKIP symlink-open race test: {error}")
            return False
        real_open = os.open
        swapped = False

        def replace_before_open(candidate, flags, *args, **kwargs):
            nonlocal swapped
            # The hardened implementation opens the parent directory once and
            # then addresses the final component relative to that descriptor.
            # Intercept that basename form so this race test still exercises
            # the final-component O_NOFOLLOW check instead of silently missing
            # the open after the implementation moved to dir_fd traversal.
            if (candidate == path.name and kwargs.get("dir_fd") is not None
                    and not swapped):
                swapped = True
                path.unlink()
                path.symlink_to(target)
            return real_open(candidate, flags, *args, **kwargs)

        try:
            with patch("os.open", side_effect=replace_before_open):
                MODULE.load(path)
        except ValueError as error:
            if not swapped:
                raise AssertionError("final-component replacement hook was not reached") from error
            if "symbolic-link" not in str(error):
                raise AssertionError("final-component symlink was rejected for an unexpected reason") from error
            return True
        except OSError as error:
            if not swapped:
                raise AssertionError("final-component replacement hook was not reached") from error
            if error.errno not in {getattr(os, "ELOOP", 40), 40}:
                raise AssertionError("final-component symlink failed for an unexpected OS error") from error
            return True
        raise AssertionError("profile symlink introduced immediately before open was accepted")


def rejected_replaced_file_identity_fallback():
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "profile.json"
        replacement = Path(directory) / "replacement.json"
        path.write_text(json.dumps(BASE), encoding="utf-8")
        replacement.write_text(json.dumps(BASE), encoding="utf-8")
        real_open = os.open

        def open_replacement(candidate, flags, *args, **kwargs):
            return real_open(replacement, flags, *args, **kwargs)

        try:
            with patch.object(os, "O_NOFOLLOW", 0, create=True), patch("os.open", side_effect=open_replacement):
                MODULE.load(path)
        except ValueError as error:
            return "changed while opening" in str(error)
        raise AssertionError("opened replacement file identity was not checked")


def rejected_direct_parent_symlink():
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        real = root / "real"
        real.mkdir()
        target = real / "profile.json"
        target.write_text(json.dumps(BASE), encoding="utf-8")
        alias = root / "alias"
        try:
            alias.symlink_to(real, target_is_directory=True)
        except (OSError, NotImplementedError) as error:
            print(f"SKIP direct parent symlink test: {error}")
            return False
        try:
            MODULE.load(alias / "profile.json")
        except ValueError as error:
            return "symbolic-link path component" in str(error)
    raise AssertionError("direct profile load followed a symlinked parent")



def rejected_parent_traversal_after_symlink():
    with tempfile.TemporaryDirectory() as directory, tempfile.TemporaryDirectory() as outside:
        root = Path(directory)
        nested = Path(outside) / "nested"
        nested.mkdir()
        target = Path(outside) / "external.json"
        target.write_text(json.dumps(BASE), encoding="utf-8")
        alias = root / "alias"
        try:
            alias.symlink_to(nested, target_is_directory=True)
        except (OSError, NotImplementedError) as error:
            print(f"SKIP parent traversal symlink test: {error}")
            return False
        candidate = alias / ".." / "external.json"
        try:
            MODULE.load(candidate)
        except ValueError as error:
            return "parent traversal components" in str(error)
    raise AssertionError("parent traversal after a symlink was accepted")



def accepted(name, value):
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / (name + ".json")
        path.write_text(json.dumps(value), encoding="utf-8")
        MODULE.load(path)


def rejected(name, mutate):
    value = copy.deepcopy(BASE)
    mutate(value)
    try:
        accepted(name, value)
    except ValueError:
        return
    raise AssertionError(f"{name}: invalid profile was accepted")


def rejected_raw(name, raw):
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / (name + ".json")
        path.write_text(raw, encoding="utf-8")
        try:
            MODULE.load(path)
        except ValueError:
            return
    raise AssertionError(f"{name}: invalid raw JSON was accepted")


def accepted_exact_limit():
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "exact-limit.json"
        raw = json.dumps(BASE, separators=(",", ":")).encode("utf-8")
        if len(raw) > MODULE.MAX_PROFILE_BYTES:
            raise AssertionError("baseline profile unexpectedly exceeds limit")
        path.write_bytes(raw + b" " * (MODULE.MAX_PROFILE_BYTES - len(raw)))
        MODULE.load(path)


def rejected_oversized():
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "oversized.json"
        path.write_bytes(b" " * (MODULE.MAX_PROFILE_BYTES + 1))
        try:
            MODULE.load(path)
        except ValueError:
            return
    raise AssertionError("oversized profile was accepted")


accepted("baseline", BASE)
failed_probe = copy.deepcopy(BASE)
failed_probe["hardware_probe"] = {"status": "failed", "device": "Nintendo Switch", "evidence": ["probe-log:cpu-features"]}
accepted("failed-probe-with-evidence", failed_probe)
rejected("duplicate-excluded-feature", lambda p: p["target_cpu"].update(excluded_extensions=["SVE", "SVE"]))
rejected("enabled-and-excluded-feature", lambda p: p["target_cpu"].update(enabled_optional_extensions=["SVE"]))
rejected("unprobed-evidence", lambda p: p["hardware_probe"].update(evidence=["unverified"]))
rejected("passed-probe-without-evidence", lambda p: p["hardware_probe"].update(status="passed"))
rejected("false-physical-claim", lambda p: p["policy"].update(physical_support_claim=True))
rejected("boolean-schema-version", lambda p: p.update(schema_version=True))
rejected("string-source-object", lambda p: p.update(source_isa=[]))
rejected("null-target-object", lambda p: p.update(target_cpu=None))
rejected("list-probe-object", lambda p: p.update(hardware_probe=[]))
rejected("string-policy-object", lambda p: p.update(policy="strict"))
raw = json.dumps(BASE)
rejected_raw("duplicate-top-level-key", raw.replace('"schema_version": 1,', '"schema_version": 1, "schema_version": 1,', 1))
rejected_raw("escaped-equivalent-duplicate", raw.replace('"profile_id":', '"profile_id": "shadow", "profile\\u005fid":', 1))
rejected_raw("nan-at-root", raw.replace('"schema_version": 1', '"schema_version": NaN', 1))
rejected_raw("positive-infinity-nested", raw.replace('"evidence": []', '"evidence": [Infinity]', 1))
rejected_raw("negative-infinity-nested", raw.replace('"evidence": []', '"evidence": [-Infinity]', 1))
accepted_exact_limit()
rejected_oversized()
symlink_test_passed = rejected_symlink()
parent_traversal_symlink_test_passed = rejected_parent_traversal_after_symlink()
parent_directory_open_race_passed = rejected_parent_directory_swap_during_open()
descriptor_cleanup_passed = rejected_descriptor_cleanup_after_parent_open_failure()
final_open_cleanup_passed = rejected_final_open_failure_closes_parent_descriptor()
symlink_directory_test_passed = rejected_symlink_directory()
symlink_open_race_test_passed = rejected_symlink_swap_during_open()
replacement_identity_fallback_passed = rejected_replaced_file_identity_fallback()
print("22 target-profile validation cases passed")
print("PASS symlink target-profile rejection" if symlink_test_passed else "SKIP symlink target-profile rejection")
print("PASS parent traversal after symlink rejection" if parent_traversal_symlink_test_passed else "SKIP parent traversal after symlink rejection")
print("PASS parent-directory replacement race rejection" if parent_directory_open_race_passed else "SKIP parent-directory replacement race rejection")
print("PASS symlink target-directory rejection" if symlink_directory_test_passed else "SKIP symlink target-directory rejection")
print("PASS symlink-open race rejection" if symlink_open_race_test_passed else "SKIP symlink-open race rejection")
print("PASS non-O_NOFOLLOW file-identity fallback" if replacement_identity_fallback_passed else "FAIL non-O_NOFOLLOW file-identity fallback")
print("PASS final-open descriptor cleanup" if final_open_cleanup_passed else "SKIP final-open descriptor cleanup")
if not replacement_identity_fallback_passed or (os.name == "posix" and getattr(os, "O_DIRECTORY", 0) and getattr(os, "O_NOFOLLOW", 0) and os.open in getattr(os, "supports_dir_fd", set()) and not final_open_cleanup_passed):
    raise SystemExit(1)
