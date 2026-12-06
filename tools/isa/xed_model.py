# SPDX-License-Identifier: GPL-3.0-or-later
"""Parse Intel XED instruction records into a deterministic neutral catalog.

XED describes encodings, operands, attributes, and architectural flag effects.
It does not provide executable instruction semantics.  This module deliberately
uses the word ``catalogued`` for imported records and leaves implementation
claims to a separate, evidence-backed support overlay.
"""

from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json
import math
import os
from os import stat as _stat
import stat
from pathlib import Path
import re
from typing import Iterable, Iterator


SCHEMA_VERSION = 1
_FIELD_RE = re.compile(r"^([A-Za-z0-9_-]+)\s*:\s*(.*)$")
_HEX_BYTE_RE = re.compile(r"^0x[0-9A-Fa-f]{2}$")
_ACCESS_QUALIFIERS = {
    "r",
    "w",
    "rw",
    "rcw",
    "crw",
    "cw",
    "r cw",
}


class XedFormatError(ValueError):
    """Raised when an XED input or source configuration is malformed."""


@dataclass(frozen=True)
class FieldValue:
    value: str
    line: int


@dataclass(frozen=True)
class XedRecord:
    source: str
    start_line: int
    end_line: int
    fields: dict[str, tuple[FieldValue, ...]]


def _normalize_space(value: str) -> str:
    return " ".join(value.split())


def _logical_lines(text: str, source: str | None = None) -> Iterator[tuple[int, str]]:
    """Yield XED logical lines, joining backslash continuations."""

    parts: list[str] = []
    start_line = 0
    for line_number, raw in enumerate(text.splitlines(), 1):
        stripped = raw.strip()
        if not start_line and (not stripped or stripped.startswith("#")):
            continue
        if not start_line:
            start_line = line_number
        if stripped.startswith("#"):
            # A comment between continued lines carries no record data.
            continue
        continued = raw.rstrip().endswith("\\")
        piece = raw.rstrip()
        if continued:
            piece = piece[:-1]
        if piece.strip():
            parts.append(piece.strip())
        if not continued:
            if parts:
                yield start_line, " ".join(parts)
            parts = []
            start_line = 0
    if start_line:
        prefix = f"{source}: " if source is not None else ""
        raise XedFormatError(f"{prefix}unterminated line continuation at line {start_line}")


def parse_records(text: str, source: str) -> list[XedRecord]:
    """Parse brace-delimited records while preserving repeated fields."""

    records: list[XedRecord] = []
    current: dict[str, list[FieldValue]] | None = None
    start_line = 0
    previous_key: str | None = None
    for line_number, logical in _logical_lines(text, source):
        line = logical.strip()
        if line == "{":
            if current is not None:
                raise XedFormatError(
                    f"{source}:{line_number}: nested record (opened at {start_line})"
                )
            current = {}
            start_line = line_number
            previous_key = None
            continue
        if line == "}":
            if current is None:
                raise XedFormatError(f"{source}:{line_number}: unmatched closing brace")
            frozen = {key: tuple(values) for key, values in current.items()}
            records.append(XedRecord(source, start_line, line_number, frozen))
            current = None
            previous_key = None
            continue
        if current is None:
            # XED files also contain non-record generators and lookup tables.
            continue
        match = _FIELD_RE.match(line)
        if match:
            key = match.group(1).upper()
            value = _normalize_space(match.group(2))
            current.setdefault(key, []).append(FieldValue(value, line_number))
            previous_key = key
            continue
        if previous_key is None:
            raise XedFormatError(f"{source}:{line_number}: expected FIELD: value")
        # Be conservative with older XED files that continue a field without a
        # trailing backslash.  Append to the most recent occurrence rather than
        # silently dropping the text.
        occurrence = current[previous_key][-1]
        combined = _normalize_space(f"{occurrence.value} {line}")
        current[previous_key][-1] = FieldValue(combined, occurrence.line)
    if current is not None:
        raise XedFormatError(f"{source}:{start_line}: unterminated record")
    return records


def _read_xed_text(path: Path, source: str) -> str:
    try:
        return path.read_text(encoding="utf-8")
    except UnicodeDecodeError as error:
        raise XedFormatError(f"{source}: input is not UTF-8") from error
    except OSError as error:
        raise XedFormatError(f"{source}: cannot read XED input: {error}") from error


def parse_xed_file(path: Path, relative_to: Path) -> list[XedRecord]:
    try:
        source = path.relative_to(relative_to).as_posix()
    except ValueError:
        source = path.as_posix()
    return parse_records(_read_xed_text(path, source), source)


def _values(record: XedRecord, key: str) -> list[str]:
    return [_normalize_space(item.value) for item in record.fields.get(key, ())]


def _parse_pattern(raw: str) -> dict[str, object]:
    tokens = raw.split()
    return {
        "raw": raw,
        "tokens": tokens,
        "literal_bytes": [token.upper() for token in tokens if _HEX_BYTE_RE.match(token)],
        "constraints": [
            token
            for token in tokens
            if "=" in token or "[" in token or token in {"mode64", "not64"}
        ],
        "prefix_rules": [token for token in tokens if "prefix" in token.lower()],
    }


def _parse_operand(raw: str) -> dict[str, object]:
    items: list[dict[str, object]] = []
    for token in raw.split():
        if "=" in token:
            slot, expression = token.split("=", 1)
        else:
            head = token.split(":", 1)[0]
            slot = head if re.match(r"^(?:REG|MEM|IMM|RELBR|AGEN|PTR)[0-9]*$", head) else ""
            # MEM0:r:d and similar operands encode the slot directly as the
            # token head; the colon components are qualifiers, not an
            # expression that should consume the access marker.
            expression = token
        parts = expression.split(":")
        qualifiers = parts[1:]
        access = next((part for part in qualifiers if part in _ACCESS_QUALIFIERS), None)
        items.append(
            {
                "slot": slot,
                "expression": parts[0],
                "qualifiers": qualifiers,
                "access": access,
            }
        )
    return {"raw": raw, "items": items}


def _parse_flags(raw: str, source: str) -> list[dict[str, object]]:
    """Preserve each conditional clause; the original field stays in fields."""
    def clause(value: str, condition: str, tokens: list[str]) -> dict[str, object]:
        actions: list[dict[str, str]] = []
        for token in tokens:
            if "-" in token:
                name, action = token.rsplit("-", 1)
            else:
                name, action = token, ""
            actions.append({"name": name.upper(), "action": action})
        return {"raw": value, "condition": condition, "actions": actions}

    remaining = raw.split("#", 1)[0].strip()
    if "[" not in remaining and "]" not in remaining:
        return [clause(raw, "", remaining.split())]
    clauses = []
    while True:
        match = re.match(r"([^,\[\]]*)\[([^\[\]]*)\]", remaining)
        if not match:
            raise XedFormatError(f"{source}: malformed FLAGS clause")
        clauses.append(clause(match.group(0).strip(), _normalize_space(match.group(1)),
                              match.group(2).split()))
        remaining = remaining[match.end():].strip()
        if not remaining:
            break
        if not remaining.startswith(","):
            raise XedFormatError(f"{source}: malformed FLAGS clause separator")
        remaining = remaining[1:].strip()
    if len(clauses) == 1:
        clauses[0]["raw"] = raw
    return clauses


def _stable_form_id(identity: dict[str, object]) -> str:
    encoded = json.dumps(
        identity, ensure_ascii=True, separators=(",", ":"), sort_keys=True
    ).encode("utf-8")
    return f"xed:{hashlib.sha256(encoded).hexdigest()[:24]}"


def normalize_record(record: XedRecord, revision: str) -> dict[str, object] | None:
    """Normalize one XED instruction record; non-ICLASS records are skipped."""

    fields = {
        key: [_normalize_space(item.value) for item in occurrences]
        for key, occurrences in sorted(record.fields.items())
    }
    iclasses = fields.get("ICLASS", [])
    if not iclasses:
        return None
    for occurrence in record.fields["ICLASS"]:
        if not _normalize_space(occurrence.value):
            raise XedFormatError(f"{record.source}:{occurrence.line}: empty ICLASS field")
    identity: dict[str, object] = {
        "iclass": iclasses,
        "iform": fields.get("IFORM", []),
        "pattern": fields.get("PATTERN", []),
        "operands": fields.get("OPERANDS", []),
    }
    form_id = _stable_form_id(identity)
    attributes: list[str] = []
    for value in fields.get("ATTRIBUTES", []):
        attributes.extend(value.split())
    return {
        "id": form_id,
        "state": "catalogued",
        "iclass": iclasses[0],
        "iforms": fields.get("IFORM", []),
        "category": (fields.get("CATEGORY") or [None])[0],
        "extension": (fields.get("EXTENSION") or [None])[0],
        "isa_set": (fields.get("ISA_SET") or [None])[0],
        "attributes": attributes,
        "patterns": [_parse_pattern(value) for value in fields.get("PATTERN", [])],
        "operands": [_parse_operand(value) for value in fields.get("OPERANDS", [])],
        "flags": [
            clause
            for occurrence in record.fields.get("FLAGS", ())
            for clause in _parse_flags(_normalize_space(occurrence.value),
                                       f"{record.source}:{occurrence.line}")
        ],
        "fields": fields,
        "provenance": [
            {
                "project": "intel-xed",
                "revision": revision,
                "file": record.source,
                "line": record.start_line,
                "end_line": record.end_line,
            }
        ],
    }


def _resolve_xed_path(path: Path, source: str) -> Path:
    try:
        return path.resolve()
    except (OSError, RuntimeError, ValueError) as error:
        raise XedFormatError(f"{source}: cannot resolve XED path: {path}") from error


def _has_xed_type(path: Path, source: str, predicate) -> bool:
    try:
        return predicate(_stat(path).st_mode)
    except (FileNotFoundError, NotADirectoryError):
        return False
    except OSError as error:
        raise XedFormatError(f"{source}: cannot stat XED path: {path}") from error


def _discover_configs(datafiles: Path) -> list[Path]:
    def fail(error: OSError) -> None:
        raise XedFormatError(f"{datafiles}: cannot scan XED configurations: {error}") from error

    configs = []
    for directory, dirs, names in os.walk(datafiles, onerror=fail):
        configs.extend(Path(directory) / name for name in dirs + names
                       if Path(name).match("files*.cfg"))
    return sorted(configs, key=lambda path: path.as_posix())


def discover_instruction_files(xed_root: Path, scope: str) -> list[Path]:
    """Resolve authoritative ``dec-instructions`` entries from XED configs."""

    xed_root = _resolve_xed_path(xed_root, str(xed_root))
    datafiles = xed_root / "datafiles"
    if not _has_xed_type(datafiles, str(datafiles), stat.S_ISDIR):
        raise XedFormatError(f"XED datafiles directory not found: {datafiles}")
    if scope == "base":
        configs = [datafiles / "files.cfg"]
    elif scope == "all":
        configs = _discover_configs(datafiles)
    else:
        raise XedFormatError(f"unsupported catalog scope: {scope}")
    files: set[Path] = set()
    directive = re.compile(r"^\s*dec-instructions\s*:\s*([^#\s]*)")
    for config in configs:
        if not _resolve_xed_path(config, str(config)).is_relative_to(xed_root):
            raise XedFormatError(f"{config}: configuration escapes XED root")
        if not _has_xed_type(config, str(config), stat.S_ISREG):
            raise XedFormatError(f"XED configuration not found: {config}")
        for line_number, line in enumerate(_read_xed_text(config, str(config)).splitlines(), 1):
            match = directive.match(line)
            if not match:
                continue
            token = match.group(1)
            if token.startswith(("\"", "'")) or token.endswith(("\"", "'")):
                if len(token) < 2 or token[0] not in ("\"", "'") or token[-1] != token[0]:
                    raise XedFormatError(f"{config}:{line_number}: mismatched dec-instructions path quotes")
                value = token[1:-1]
            else:
                value = token
            if not value:
                raise XedFormatError(f"{config}:{line_number}: empty dec-instructions path")
            if "\x00" in value:
                raise XedFormatError(f"{config}:{line_number}: NUL in dec-instructions path")
            instruction_file = _resolve_xed_path(config.parent / value, f"{config}:{line_number}")
            if not instruction_file.is_relative_to(xed_root):
                raise XedFormatError(
                    f"{config}:{line_number}: instruction file escapes XED root: {value}"
                )
            if not _has_xed_type(instruction_file, f"{config}:{line_number}", stat.S_ISREG):
                raise XedFormatError(
                    f"{config}:{line_number}: instruction file not found: {value}"
                )
            files.add(instruction_file)
    if not files:
        raise XedFormatError(f"no dec-instructions entries found for scope {scope}")
    return sorted(files, key=lambda path: path.relative_to(xed_root).as_posix())


def build_catalog(
    xed_root: Path,
    source: dict[str, object],
    scope: str,
) -> dict[str, object]:
    """Build a deterministic catalog and merge exact duplicate records."""

    xed_root = _resolve_xed_path(xed_root, str(xed_root))
    revision = str(source["revision"])
    instruction_files = discover_instruction_files(xed_root, scope)
    by_id: dict[str, dict[str, object]] = {}
    parsed_record_count = 0
    skipped_record_count = 0
    for path in instruction_files:
        records = parse_xed_file(path, xed_root)
        parsed_record_count += len(records)
        for record in records:
            form = normalize_record(record, revision)
            if form is None:
                skipped_record_count += 1
                continue
            form_id = str(form["id"])
            previous = by_id.get(form_id)
            if previous is None:
                by_id[form_id] = form
                continue
            comparable = {key: value for key, value in form.items() if key != "provenance"}
            old_comparable = {
                key: value for key, value in previous.items() if key != "provenance"
            }
            if comparable != old_comparable:
                raise XedFormatError(f"stable ID collision for {form_id}")
            previous["provenance"].extend(form["provenance"])  # type: ignore[union-attr]
    forms = sorted(
        by_id.values(),
        key=lambda form: (str(form["iclass"]), str(form["id"])),
    )
    for form in forms:
        form["provenance"] = sorted(
            form["provenance"],  # type: ignore[arg-type]
            key=lambda item: (item["file"], item["line"]),
        )
    extensions: dict[str, int] = {}
    for form in forms:
        extension = str(form["extension"] or "UNSPECIFIED")
        extensions[extension] = extensions.get(extension, 0) + 1
    statistics = {
        "source_files": len(instruction_files),
        "parsed_records": parsed_record_count,
        "skipped_non_instruction_records": skipped_record_count,
        "catalogued_forms": len(forms),
        "unique_iclasses": len({str(form["iclass"]) for form in forms}),
        "forms_with_iform": sum(bool(form["iforms"]) for form in forms),
        "forms_without_iform": sum(not form["iforms"] for form in forms),
        "forms_with_repeated_patterns": sum(len(form["patterns"]) > 1 for form in forms),
        "extensions": dict(sorted(extensions.items())),
    }
    return {
        "schema_version": SCHEMA_VERSION,
        "architecture": "x86",
        "catalog_state": "catalogued",
        "scope": scope,
        "source": source,
        "instruction_files": [
            path.relative_to(xed_root).as_posix() for path in instruction_files
        ],
        "statistics": statistics,
        "forms": forms,
    }


def canonical_json_bytes(value: object) -> bytes:
    """Serialize generated artifacts reproducibly."""

    return (
        json.dumps(value, ensure_ascii=False, indent=2, sort_keys=True) + "\n"
    ).encode("utf-8")


def load_json(path: Path) -> object:
    def reject_duplicate_keys(pairs: list[tuple[str, object]]) -> dict[str, object]:
        result: dict[str, object] = {}
        for key, value in pairs:
            if key in result:
                raise XedFormatError(f"{path}: duplicate JSON key {key!r}")
            result[key] = value
        return result

    def reject_constant(token: str) -> object:
        raise XedFormatError(f"{path}: invalid JSON constant {token}")

    def parse_integer(token: str) -> int:
        try:
            return int(token)
        except ValueError as error:
            raise XedFormatError(f"{path}: JSON integer exceeds parser limit") from error

    def parse_finite_float(token: str) -> float:
        value = float(token)
        if not math.isfinite(value):
            raise XedFormatError(f"{path}: JSON number exceeds finite float range")
        return value

    try:
        return json.loads(path.read_text(encoding="utf-8"),
                          object_pairs_hook=reject_duplicate_keys,
                          parse_constant=reject_constant, parse_int=parse_integer,
                          parse_float=parse_finite_float)
    except UnicodeDecodeError as error:
        raise XedFormatError(f"{path}: invalid UTF-8: {error}") from error
    except json.JSONDecodeError as error:
        raise XedFormatError(f"{path}: invalid JSON: {error}") from error
    except RecursionError as error:
        raise XedFormatError(f"{path}: JSON nesting exceeds parser limit") from error


def require_source_lock(value: object, path: Path) -> dict[str, object]:
    if not isinstance(value, dict):
        raise XedFormatError(f"{path}: source lock must be a JSON object")
    required = {"name", "url", "revision", "license", "default_scope"}
    missing = sorted(required - value.keys())
    if missing:
        raise XedFormatError(f"{path}: missing source lock fields: {', '.join(missing)}")
    revision = value.get("revision")
    if not isinstance(revision, str) or not re.fullmatch(r"[0-9a-f]{40}", revision):
        raise XedFormatError(f"{path}: revision must be a lowercase 40-digit Git SHA")
    if value.get("name") != "intel-xed":
        raise XedFormatError(f"{path}: unsupported source name {value.get('name')!r}")
    if value.get("license") != "Apache-2.0":
        raise XedFormatError(f"{path}: expected Intel XED Apache-2.0 license")
    if value.get("default_scope") not in ("base", "all"):
        raise XedFormatError(f"{path}: default_scope must be base or all")
    return dict(value)
