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
from pathlib import Path
import re
from typing import Iterable, Iterator


SCHEMA_VERSION = 1
_FIELD_RE = re.compile(r"^([A-Za-z0-9_-]+)\s*:\s*(.*)$")
_HEX_BYTE_RE = re.compile(r"^0x[0-9A-Fa-f]{2}$")
# Execution, addressing, stack and operand-size predicates in the pinned
# datafiles/xed-state-bits.txt. Preserve their spelling and source order.
_MODE_SIZE_PREDICATES = frozenset({
    "mode16", "mode32", "mode64", "not16", "not64",
    "eamode16", "eamode32", "eamode64", "eanot16",
    "smode16", "smode32", "smode64",
    "eosz8", "eosz16", "eosz32", "eosz64", "not_eosz16", "eosznot64",
})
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


def _logical_lines(text: str) -> Iterator[tuple[int, str]]:
    """Yield XED logical lines, joining backslash continuations."""

    parts: list[str] = []
    start_line = 0
    for line_number, raw in enumerate(text.splitlines(), 1):
        stripped = raw.strip()
        if not parts and (not stripped or stripped.startswith("#")):
            continue
        if not parts:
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
    if parts:
        raise XedFormatError(f"unterminated line continuation at line {start_line}")


def parse_records(text: str, source: str) -> list[XedRecord]:
    """Parse brace-delimited records while preserving repeated fields."""

    records: list[XedRecord] = []
    current: dict[str, list[FieldValue]] | None = None
    start_line = 0
    previous_key: str | None = None
    for line_number, logical in _logical_lines(text):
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


def parse_xed_file(path: Path, relative_to: Path) -> list[XedRecord]:
    try:
        source = path.relative_to(relative_to).as_posix()
    except ValueError:
        source = path.as_posix()
    try:
        text = path.read_text(encoding="utf-8")
    except UnicodeDecodeError as error:
        raise XedFormatError(f"{source}: input is not UTF-8") from error
    return parse_records(text, source)


def _values(record: XedRecord, key: str) -> list[str]:
    return [_normalize_space(item.value) for item in record.fields.get(key, ())]


_MODRM_FIELDS = {"MOD": (4, "mm"), "REG": (8, "rrr"), "RM": (8, "nnn")}
_MODRM_TOKEN = re.compile(r"(MOD|REG|RM)(?:\[([^]]+)\]|(!?=)([0-9]+))")


def _modrm_domains(tokens: list[str]) -> dict[str, list[int]] | None:
    """Allowed raw field values from explicit ModR/M tokens in this alternative.

    These are necessary conditions. Nonterminals, prefixes and ISA mode may
    restrict a byte further. A literal opcode byte is never inferred as ModR/M.
    """
    if not any(token.startswith("MOD[") for token in tokens):
        return None
    domains = {name: set(range(limit)) for name, (limit, _) in _MODRM_FIELDS.items()}
    for token in tokens:
        if not re.match(r"^(?:MOD|REG|RM)(?:\[|!?=)", token):
            continue
        match = _MODRM_TOKEN.fullmatch(token)
        if match is None:
            raise XedFormatError(f"unrecognized ModR/M predicate: {token}")
        name, capture, operator, number = match.groups()
        limit, wildcard = _MODRM_FIELDS[name]
        if capture == wildcard:
            continue
        if operator:
            values = {int(number)}
        elif re.fullmatch(r"0b[01]+", capture):
            values = {int(capture, 2)}
        elif re.fullmatch(r"[0-9]+-[0-9]+", capture):
            low, high = map(int, capture.split("-"))
            if not 0 <= low <= high < limit:
                raise XedFormatError(f"invalid ModR/M range: {token}")
            values = set(range(low, high + 1))
        else:
            raise XedFormatError(f"unrecognized ModR/M capture: {token}")
        if any(value >= limit for value in values):
            raise XedFormatError(f"out-of-range ModR/M predicate: {token}")
        if operator == "!=":
            domains[name].difference_update(values)
        else:
            domains[name].intersection_update(values)
    return {name: sorted(values) for name, values in domains.items()}


# The two pp bits in the instruction stream differ from XED's internal
# VEX_PREFIX numbering for F2/F3. VL here is the normalized XED field:
# EVEX embedded rounding can repurpose the physical L'L bits.
_XED_MAP = {
    "VMAP0": 0, "V0F": 1, "V0F38": 2, "V0F3A": 3,
    "MAP4": 4, "MAP5": 5, "MAP6": 6, "MAP7": 7,
    "XMAP8": 8, "XMAP9": 9, "XMAPA": 10,
}
_XED_W = {"W0": 0, "W1": 1, "norexw_prefix": 0, "rexw_prefix": 1}
_VECTOR_PP = {"VNP": 0, "V66": 1, "VF3": 2, "VF2": 3}
_VECTOR_VL = {"VL128": 0, "VL256": 1, "VL512": 2}


# Encoded payloads from xed-immediates.txt and avx/avx-imm.txt.
# Widths correspond to effective operand sizes 16, 32, 64. SE_IMM8
# consumes a byte shared with a register selector; ONE consumes no byte.
_IMMEDIATE_READS = {
    "UIMM8()": (0, (8, 8, 8)),
    "UIMM8_1()": (1, (8, 8, 8)),
    "SIMM8()": (0, (8, 8, 8)),
    "SE_IMM8()": (0, (8, 8, 8)),
    "UIMM16()": (0, (16, 16, 16)),
    "UIMM32()": (0, (32, 32, 32)),
    "UIMMv()": (0, (16, 32, 64)),
    "SIMMz()": (0, (16, 32, 32)),
}


def _explicit_selector(tokens: list[str], aliases: dict[str, int]) -> int | None:
    values = {aliases[token] for token in tokens if token in aliases}
    if len(values) > 1:
        raise XedFormatError("conflicting XED selectors: " + " ".join(tokens))
    return next(iter(values), None)


def _parse_pattern(raw: str) -> dict[str, object]:
    tokens = raw.split()
    reads = []
    for token in tokens:
        if token in _IMMEDIATE_READS:
            slot, widths = _IMMEDIATE_READS[token]
            reads.append({"rule": token, "slot": slot,
                          "bits_by_operand_size": dict(zip(("16", "32", "64"), widths))})
    # MEMDISPv is the inline absolute offset, not a ModR/M displacement
    # or an immediate operand. Its wire width follows EASZ, not EOSZ.
    moffs = {"16": 16, "32": 32, "64": 64} if "MEMDISPv()" in tokens else None
    return {
        "raw": raw,
        "tokens": tokens,
        "moffs_bits_by_address_size": moffs,
        "modrm_domains": _modrm_domains(tokens),
        "explicit_immediate_reads": reads,
        "explicit_xed_map": _explicit_selector(tokens, _XED_MAP),
        "explicit_xed_w": _explicit_selector(tokens, _XED_W),
        "encoded_pp": _explicit_selector(tokens, _VECTOR_PP),
        "explicit_xed_vl": _explicit_selector(tokens, _VECTOR_VL),
        "literal_bytes": [token.upper() for token in tokens if _HEX_BYTE_RE.match(token)],
        "constraints": [
            token
            for token in tokens
            if "=" in token or "[" in token or token in _MODE_SIZE_PREDICATES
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


def _parse_flags(raw: str) -> dict[str, object]:
    open_bracket = raw.find("[")
    close_bracket = raw.rfind("]")
    if open_bracket >= 0 and close_bracket > open_bracket:
        condition = _normalize_space(raw[:open_bracket])
        tokens = raw[open_bracket + 1 : close_bracket].split()
    else:
        condition = ""
        tokens = raw.split()
    actions: list[dict[str, str]] = []
    for token in tokens:
        if "-" in token:
            name, action = token.rsplit("-", 1)
        else:
            name, action = token, ""
        actions.append({"name": name.upper(), "action": action})
    return {"raw": raw, "condition": condition, "actions": actions}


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
        "flags": [_parse_flags(value) for value in fields.get("FLAGS", [])],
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


def discover_instruction_files(xed_root: Path, scope: str) -> list[Path]:
    """Resolve authoritative ``dec-instructions`` entries from XED configs."""

    datafiles = xed_root / "datafiles"
    if not datafiles.is_dir():
        raise XedFormatError(f"XED datafiles directory not found: {datafiles}")
    if scope == "base":
        configs = [datafiles / "files.cfg"]
    elif scope == "all":
        configs = sorted(datafiles.rglob("files*.cfg"), key=lambda path: path.as_posix())
    else:
        raise XedFormatError(f"unsupported catalog scope: {scope}")
    files: set[Path] = set()
    directive = re.compile(r"^\s*dec-instructions\s*:\s*([^#\s]+)")
    for config in configs:
        if not config.is_file():
            raise XedFormatError(f"XED configuration not found: {config}")
        for line_number, line in enumerate(config.read_text(encoding="utf-8").splitlines(), 1):
            match = directive.match(line)
            if not match:
                continue
            value = match.group(1).strip("\"'")
            instruction_file = (config.parent / value).resolve()
            if not instruction_file.is_file():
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
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as error:
        raise XedFormatError(f"{path}: invalid JSON: {error}") from error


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
    if value.get("default_scope") not in {"base", "all"}:
        raise XedFormatError(f"{path}: default_scope must be base or all")
    return dict(value)
