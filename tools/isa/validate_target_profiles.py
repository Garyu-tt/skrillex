#!/usr/bin/env python3
"""Validate conservative, machine-readable source/target ISA profiles."""
import json
import sys
import unicodedata
from pathlib import Path

MAX_PROFILE_BYTES = 1_048_576


def _canonical_identifier(value):
    return (isinstance(value, str) and bool(value.strip()) and value == value.strip() and
            unicodedata.normalize("NFC", value) == value and
            not any(unicodedata.category(char) in {"Cc", "Cf", "Cs", "Zl", "Zp"} for char in value))


def _unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate JSON object key: {key}")
        result[key] = value
    return result


def _reject_constant(token):
    raise ValueError(f"non-standard JSON numeric constant: {token}")


def _validate_json_nesting(text: str, max_depth: int = 64):
    stack = []
    in_string = False
    escaped = False
    matching_open = {"]": "[", "}": "{"}
    for character in text:
        if in_string:
            if escaped:
                escaped = False
            elif character == "\\":
                escaped = True
            elif character == '"':
                in_string = False
            continue
        if character == '"':
            in_string = True
        elif character in "[{":
            stack.append(character)
            if len(stack) > max_depth:
                raise ValueError(f"JSON nesting exceeds {max_depth} levels")
        elif character in "]}":
            if not stack or stack[-1] != matching_open[character]:
                raise ValueError("mismatched JSON nesting delimiter")
            stack.pop()
    if in_string:
        raise ValueError("unterminated JSON string")
    if stack:
        raise ValueError("unterminated JSON nesting")


def load(path: Path):
    if path.is_symlink():
        raise ValueError(f"{path}: symbolic-link target profiles are not allowed")
    with path.open("rb") as stream:
        raw = stream.read(MAX_PROFILE_BYTES + 1)
    if len(raw) > MAX_PROFILE_BYTES:
        raise ValueError(f"{path}: profile exceeds {MAX_PROFILE_BYTES}-byte limit")
    text = raw.decode("utf-8")
    _validate_json_nesting(text)
    value = json.loads(text, object_pairs_hook=_unique_object, parse_constant=_reject_constant)
    if not isinstance(value, dict):
        raise ValueError(f"{path}: profile must be an object")
    required = {"schema_version", "profile_id", "status", "source_isa", "target_cpu", "hardware_probe", "policy"}
    if set(value) != required:
        raise ValueError(f"{path}: top-level keys differ: missing={sorted(required-set(value))}, extra={sorted(set(value)-required)}")
    if (type(value["schema_version"]) is not int or value["schema_version"] != 1 or not _canonical_identifier(value["profile_id"])):
        raise ValueError(f"{path}: invalid schema version or profile id")
    if not _canonical_identifier(value["status"]):
        raise ValueError(f"{path}: status must be a canonical non-empty identifier")
    source = value["source_isa"]
    if not isinstance(source, dict):
        raise ValueError(f"{path}: source_isa must be an object")
    if set(source) != {"architecture", "catalog", "catalog_revision", "catalog_scope", "coverage_complete"}:
        raise ValueError(f"{path}: source_isa keys differ from the schema")
    catalog_scope = source.get("catalog_scope")
    if (source.get("architecture") != "x86-64" or
            not isinstance(catalog_scope, str) or catalog_scope not in {"base", "all"}):
        raise ValueError(f"{path}: unsupported source ISA declaration")
    if (not _canonical_identifier(source.get("catalog")) or
            not _canonical_identifier(source.get("catalog_revision"))):
        raise ValueError(f"{path}: source catalog name and revision must be non-empty strings")
    if not isinstance(source.get("coverage_complete"), bool):
        raise ValueError(f"{path}: source catalog completeness must be explicit")
    target = value["target_cpu"]
    if not isinstance(target, dict):
        raise ValueError(f"{path}: target_cpu must be an object")
    if set(target) != {"vendor", "microarchitecture", "soc", "architecture", "execution_state", "required_extensions", "enabled_optional_extensions", "excluded_extensions"}:
        raise ValueError(f"{path}: target_cpu keys differ from the schema")
    for key in ("vendor", "microarchitecture", "soc", "architecture", "execution_state"):
        if not _canonical_identifier(target.get(key)):
            raise ValueError(f"{path}: target_cpu.{key} is required")
    for key in ("required_extensions", "enabled_optional_extensions", "excluded_extensions"):
        items = target.get(key)
        if not isinstance(items, list) or any(not _canonical_identifier(item) for item in items):
            raise ValueError(f"{path}: target_cpu.{key} must be a string list")
        if len(items) != len(set(items)):
            raise ValueError(f"{path}: duplicate target_cpu.{key} entries")
    required_extensions = set(target["required_extensions"])
    optional_extensions = set(target["enabled_optional_extensions"])
    excluded_extensions = set(target["excluded_extensions"])
    if (required_extensions & optional_extensions or
            required_extensions & excluded_extensions or
            optional_extensions & excluded_extensions):
        raise ValueError(f"{path}: required, optional and excluded extensions must be disjoint")
    probe = value["hardware_probe"]
    if not isinstance(probe, dict):
        raise ValueError(f"{path}: hardware_probe must be an object")
    if set(probe) != {"status", "device", "evidence"}:
        raise ValueError(f"{path}: hardware_probe keys differ from the schema")
    probe_status = probe.get("status")
    device = probe.get("device")
    evidence = probe.get("evidence")
    if not isinstance(probe_status, str) or probe_status not in {"not-performed", "passed", "failed"}:
        raise ValueError(f"{path}: invalid hardware probe status")
    if not _canonical_identifier(device):
        raise ValueError(f"{path}: hardware probe device must be a canonical non-empty string")
    if (not isinstance(evidence, list) or
            any(not _canonical_identifier(item) for item in evidence)):
        raise ValueError(f"{path}: hardware probe evidence must contain canonical non-empty strings")
    policy = value["policy"]
    if not isinstance(policy, dict):
        raise ValueError(f"{path}: policy must be an object")
    if set(policy) != {"unknown_features", "later_architecture_extensions", "physical_support_claim"}:
        raise ValueError(f"{path}: policy keys differ from the schema")
    if (policy.get("unknown_features") != "disabled" or
            policy.get("later_architecture_extensions") != "reject-unless-probed-and-qualified" or
            policy.get("physical_support_claim") is not (probe["status"] == "passed")):
        raise ValueError(f"{path}: policy must not claim unprobed physical support")
    if probe["status"] != "passed" and target["enabled_optional_extensions"]:
        raise ValueError(f"{path}: optional features require a passed physical probe")
    if probe["status"] == "not-performed" and probe["evidence"]:
        raise ValueError(f"{path}: an unperformed probe cannot contain evidence")
    if probe["status"] == "passed" and not probe["evidence"]:
        raise ValueError(f"{path}: passed hardware probe requires evidence")
    return value


def _reject_symlink_components(path: Path, repository_root: Path):
    root = repository_root.resolve()
    candidate = path if path.is_absolute() else root / path
    try:
        relative = candidate.relative_to(root)
    except ValueError:
        raise ValueError(f"{path}: path escapes repository")
    current = root
    for component in relative.parts:
        current = current / component
        if current.is_symlink():
            raise ValueError(f"{current}: symbolic-link path component is not allowed")
        try:
            current.resolve(strict=True).relative_to(root)
        except (OSError, ValueError):
            raise ValueError(f"{current}: path is missing or escapes repository")


def main():
    repository_root = Path.cwd().resolve()
    target_directory = Path("isa/targets")
    try:
        _reject_symlink_components(target_directory, repository_root)
    except ValueError as error:
        raise SystemExit(str(error))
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
