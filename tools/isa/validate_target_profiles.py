#!/usr/bin/env python3
"""Validate conservative, machine-readable source/target ISA profiles."""
import errno
import json
import os
import stat
import sys
from pathlib import Path

MAX_PROFILE_BYTES = 1_048_576
_SUPPORTS_DIR_FD_OPEN = os.open in getattr(os, "supports_dir_fd", set())


def _unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate JSON object key: {key}")
        result[key] = value
    return result


def _reject_constant(token):
    raise ValueError(f"non-standard JSON numeric constant: {token}")


def _open_profile_descriptor(path: Path, flags: int) -> int:
    directory_flag = getattr(os, "O_DIRECTORY", 0)
    nofollow = getattr(os, "O_NOFOLLOW", 0)
    if (os.name != "posix" or not directory_flag or not nofollow or
            not _SUPPORTS_DIR_FD_OPEN):
        return os.open(path, flags)

    absolute = path.absolute()
    parts = absolute.parts
    directory_fd = os.open(parts[0], os.O_RDONLY | directory_flag)
    try:
        for component in parts[1:-1]:
            next_fd = os.open(component, os.O_RDONLY | directory_flag | nofollow,
                              dir_fd=directory_fd)
            os.close(directory_fd)
            directory_fd = next_fd
        return os.open(parts[-1], flags, dir_fd=directory_fd)
    finally:
        os.close(directory_fd)


def _read_regular_profile(path: Path) -> bytes:
    nofollow = getattr(os, "O_NOFOLLOW", 0)
    flags = os.O_RDONLY | getattr(os, "O_BINARY", 0) | getattr(os, "O_NONBLOCK", 0) | nofollow
    try:
        descriptor = _open_profile_descriptor(path, flags)
    except OSError as error:
        if nofollow and error.errno in {errno.ELOOP, getattr(errno, "EMLINK", errno.ELOOP)}:
            raise ValueError(f"{path}: symbolic-link target profiles are not allowed") from error
        raise
    try:
        opened = os.fstat(descriptor)
        if not stat.S_ISREG(opened.st_mode):
            raise ValueError(f"{path}: target profile must be a regular file")
        if not nofollow:
            current = path.lstat()
            if (current.st_dev, current.st_ino) != (opened.st_dev, opened.st_ino):
                raise ValueError(f"{path}: target profile changed while opening")
        with os.fdopen(descriptor, "rb") as stream:
            descriptor = -1
            return stream.read(MAX_PROFILE_BYTES + 1)
    finally:
        if descriptor >= 0:
            os.close(descriptor)


def _reject_symlink_path_components(path: Path):
    if ".." in path.parts:
        raise ValueError(f"{path}: parent traversal components are not allowed")
    candidate = path.absolute()
    for component in reversed(candidate.parents):
        if component.is_symlink():
            raise ValueError(f"{component}: symbolic-link path component is not allowed")
    if candidate.is_symlink():
        raise ValueError(f"{candidate}: symbolic-link target profiles are not allowed")


def load(path: Path):
    _reject_symlink_path_components(path)
    if path.is_symlink():
        raise ValueError(f"{path}: symbolic-link target profiles are not allowed")
    raw = _read_regular_profile(path)
    if len(raw) > MAX_PROFILE_BYTES:
        raise ValueError(f"{path}: profile exceeds {MAX_PROFILE_BYTES}-byte limit")
    text = raw.decode("utf-8")
    value = json.loads(text, object_pairs_hook=_unique_object, parse_constant=_reject_constant)
    if not isinstance(value, dict):
        raise ValueError(f"{path}: profile must be an object")
    required = {"schema_version", "profile_id", "status", "source_isa", "target_cpu", "hardware_probe", "policy"}
    if set(value) != required:
        raise ValueError(f"{path}: top-level keys differ: missing={sorted(required-set(value))}, extra={sorted(set(value)-required)}")
    if type(value["schema_version"]) is not int or value["schema_version"] != 1 or not isinstance(value["profile_id"], str) or not value["profile_id"].strip():
        raise ValueError(f"{path}: invalid schema version or profile id")
    source = value["source_isa"]
    if not isinstance(source, dict):
        raise ValueError(f"{path}: source_isa must be an object")
    if source.get("architecture") != "x86-64" or source.get("catalog_scope") not in {"base", "all"}:
        raise ValueError(f"{path}: unsupported source ISA declaration")
    if not isinstance(source.get("coverage_complete"), bool) or not source.get("catalog_revision"):
        raise ValueError(f"{path}: source catalog must be pinned and completeness explicit")
    target = value["target_cpu"]
    if not isinstance(target, dict):
        raise ValueError(f"{path}: target_cpu must be an object")
    for key in ("vendor", "microarchitecture", "soc", "architecture", "execution_state"):
        if not isinstance(target.get(key), str) or not target[key].strip():
            raise ValueError(f"{path}: target_cpu.{key} is required")
    for key in ("required_extensions", "enabled_optional_extensions", "excluded_extensions"):
        items = target.get(key)
        if not isinstance(items, list) or any(not isinstance(item, str) or not item for item in items):
            raise ValueError(f"{path}: target_cpu.{key} must be a string list")
        if len(items) != len(set(items)):
            raise ValueError(f"{path}: duplicate target_cpu.{key} entries")
    if set(target["enabled_optional_extensions"]) & set(target["excluded_extensions"]):
        raise ValueError(f"{path}: an extension cannot be enabled and excluded")
    probe = value["hardware_probe"]
    if not isinstance(probe, dict):
        raise ValueError(f"{path}: hardware_probe must be an object")
    if probe.get("status") not in {"not-performed", "passed", "failed"} or not isinstance(probe.get("evidence"), list):
        raise ValueError(f"{path}: invalid hardware probe record")
    policy = value["policy"]
    if not isinstance(policy, dict):
        raise ValueError(f"{path}: policy must be an object")
    if policy.get("unknown_features") != "disabled" or policy.get("physical_support_claim") is not (probe["status"] == "passed"):
        raise ValueError(f"{path}: policy must not claim unprobed physical support")
    if probe["status"] != "passed" and target["enabled_optional_extensions"]:
        raise ValueError(f"{path}: optional features require a passed physical probe")
    if probe["status"] == "not-performed" and probe["evidence"]:
        raise ValueError(f"{path}: an unperformed probe cannot contain evidence")
    if probe["status"] == "passed" and not probe["evidence"]:
        raise ValueError(f"{path}: passed hardware probe requires evidence")
    return value


def main():
    repository_root = Path.cwd().resolve()
    target_directory = Path("isa/targets")
    if target_directory.is_symlink():
        raise SystemExit(f"{target_directory}: target profile directory must not be a symlink")
    try:
        target_directory.resolve().relative_to(repository_root)
    except ValueError:
        raise SystemExit(f"{target_directory}: target profile directory escapes repository")
    paths = sorted(target_directory.glob("*.json"))
    if not paths:
        raise SystemExit("no target profiles found")
    for path in paths:
        load(path)
        print(f"PASS {path}")
    print(f"{len(paths)} target profiles validated")


if __name__ == "__main__":
    try:
        main()
    except (OSError, UnicodeError, ValueError, json.JSONDecodeError) as error:
        print(error, file=sys.stderr)
        raise SystemExit(1)
