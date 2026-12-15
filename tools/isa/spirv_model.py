# SPDX-License-Identifier: GPL-3.0-or-later
"""Strict importer model for the Khronos SPIR-V core JSON grammar.

The machine-readable grammar is a syntax and inventory source.  It does not
define executable shader semantics, validation behavior, or a target backend.
Imported instructions therefore remain in the ``catalogued`` state until a
separate evidence overlay makes narrower implementation claims.
"""

from __future__ import annotations

from bisect import insort
from collections import Counter
from itertools import chain
import hashlib
import json
import math
import os
from pathlib import Path, PurePosixPath
import re
import stat
from typing import Any


SCHEMA_VERSION = 1
# Bound memory for external JSON inputs, including growth after the descriptor stat.
MAX_JSON_BYTES = 64 * 1024 * 1024
GRAMMAR_RELATIVE_PATH = "include/spirv/unified1/spirv.core.grammar.json"
_VERSION_RE = re.compile(r"^(?:None|[0-9]+\.[0-9]+)$")
_HEX_SHA_RE = re.compile(r"^[0-9a-f]{40}$")
_HEX_DIGEST_RE = re.compile(r"^[0-9a-f]{64}$")
_OPERAND_CATEGORIES = {"BitEnum", "ValueEnum", "Id", "Literal", "Composite"}
_QUANTIFIERS = {"?", "*"}
_SURROGATE_RE = re.compile(r"[\ud800-\udfff]")


class SpirvFormatError(ValueError):
    """Raised when a source lock or SPIR-V grammar violates the contract."""


def _diagnostic_label(value: str, limit: int = 64) -> str:
    prefix = value[:limit]
    rendered = prefix if prefix.isprintable() else repr(prefix)
    if len(value) > limit:
        rendered += f"... ({len(value)} characters)"
    return rendered


def _reject_json_constant(value: str) -> None:
    raise SpirvFormatError(f"non-standard JSON constant is not allowed: {value}")


def _unique_object(pairs: list[tuple[str, object]]) -> dict[str, object]:
    result: dict[str, object] = {}
    for key, value in pairs:
        if key in result:
            # Bound diagnostic allocation before repr escapes untrusted input.
            label = repr(key[:64])
            if len(key) > 64:
                label += f"... ({len(key)} characters)"
            raise SpirvFormatError(f"duplicate JSON object key: {label}")
        result[key] = value
    return result


def _finite_json_float(value: str) -> float:
    result = float(value)
    if not math.isfinite(result):
        raise SpirvFormatError("non-finite JSON numeric value")
    return result


def _require_unicode_scalars(value: object, source: str) -> None:
    # Retain one iterator per nesting level instead of copying siblings.
    pending = [iter((value,))]
    while pending:
        try:
            item = next(pending[-1])
        except StopIteration:
            pending.pop()
            continue
        if isinstance(item, str):
            # A surrogate search avoids allocating a second copy of long strings.
            if not item.isascii() and _SURROGATE_RE.search(item):
                raise SpirvFormatError(f"{source}: unpaired JSON Unicode surrogate")
        elif isinstance(item, dict):
            pending.append(chain(reversed(item.values()), reversed(item)))
        elif isinstance(item, list):
            pending.append(reversed(item))


def parse_json_bytes(data: bytes, source: str) -> object:
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError as error:
        raise SpirvFormatError(f"{source}: grammar is not UTF-8") from error
    try:
        value = json.loads(
            text,
            object_pairs_hook=_unique_object,
            parse_constant=_reject_json_constant,
            parse_float=_finite_json_float,
        )
        _require_unicode_scalars(value, source)
        return value
    except json.JSONDecodeError as error:
        raise SpirvFormatError(f"{source}: invalid JSON: {error}") from error
    except SpirvFormatError:
        raise
    except RecursionError as error:
        raise SpirvFormatError(f"{source}: JSON nesting exceeds decoder limit") from error
    except ValueError as error:
        raise SpirvFormatError(f"{source}: invalid JSON numeric value") from error


def _read_json_bytes(path: Path) -> bytes:
    try:
        initial = path.stat()
        if not stat.S_ISREG(initial.st_mode):
            raise SpirvFormatError(f"expected a regular JSON file: {path}")
        if initial.st_size > MAX_JSON_BYTES:
            raise SpirvFormatError(f"JSON file exceeds {MAX_JSON_BYTES} bytes: {path}")
        flags = os.O_RDONLY | getattr(os, "O_BINARY", 0) | getattr(os, "O_NONBLOCK", 0)
        fd = os.open(path, flags)
        primary = None
        try:
            opened = os.fstat(fd)
            if not stat.S_ISREG(opened.st_mode):
                raise SpirvFormatError(f"expected a regular JSON file: {path}")
            fields = ("st_mode", "st_dev", "st_ino", "st_size", "st_mtime_ns", "st_ctime_ns")
            if any(getattr(initial, field) != getattr(opened, field) for field in fields):
                raise SpirvFormatError(f"JSON pathname changed before read: {path}")
            if opened.st_size > MAX_JSON_BYTES:
                raise SpirvFormatError(f"JSON file exceeds {MAX_JSON_BYTES} bytes: {path}")
            read_error = None
            try:
                with os.fdopen(fd, "rb", closefd=False) as stream:
                    try:
                        data = stream.read(MAX_JSON_BYTES + 1)
                        if len(data) > MAX_JSON_BYTES:
                            raise SpirvFormatError(f"JSON file exceeds {MAX_JSON_BYTES} bytes: {path}")
                        if len(data) != opened.st_size:
                            raise SpirvFormatError(f"JSON file changed or was incompletely read: {path}")
                    except (OSError, SpirvFormatError) as error:
                        read_error = error
                        raise
            except OSError as cleanup:
                if read_error is not None and cleanup is not read_error:
                    raise SpirvFormatError(
                        f"cannot read {path}: {read_error}; JSON stream cleanup failed: {cleanup}"
                    ) from read_error
                raise
            finished = os.fstat(fd)
            if any(getattr(opened, field) != getattr(finished, field) for field in fields):
                raise SpirvFormatError(f"JSON file changed during read: {path}")
            current = path.stat()
            if any(getattr(finished, field) != getattr(current, field) for field in fields):
                raise SpirvFormatError(f"JSON pathname changed during read: {path}")
        except (OSError, SpirvFormatError) as error:
            primary = error
            raise
        finally:
            try:
                os.close(fd)
            except OSError as cleanup:
                if primary is not None:
                    raise SpirvFormatError(
                        f"cannot read {path}: {primary}; JSON descriptor cleanup failed: {cleanup}"
                    ) from primary
                raise
        return data
    except OSError as error:
        raise SpirvFormatError(f"cannot read {path}: {error}") from error


def load_json(path: Path) -> object:
    return parse_json_bytes(_read_json_bytes(path), str(path))


def _require_object(value: object, where: str) -> dict[str, object]:
    if not isinstance(value, dict):
        raise SpirvFormatError(f"{where} must be a JSON object")
    return value


def _require_list(value: object, where: str) -> list[object]:
    if not isinstance(value, list):
        raise SpirvFormatError(f"{where} must be a JSON array")
    return value


def _require_string(value: object, where: str) -> str:
    if not isinstance(value, str) or not value:
        raise SpirvFormatError(f"{where} must be a non-empty string")
    _require_unicode_scalars(value, where)
    return value


def _require_integer(value: object, where: str, maximum: int = 0xFFFFFFFF) -> int:
    if isinstance(value, bool) or not isinstance(value, int):
        raise SpirvFormatError(f"{where} must be an integer")
    if value < 0 or value > maximum:
        raise SpirvFormatError(f"{where} is outside 0..{maximum}")
    return value


def _check_keys(
    value: dict[str, object],
    required: set[str],
    optional: set[str],
    where: str,
) -> None:
    if any(not isinstance(key, str) for key in value):
        raise SpirvFormatError(f"{where} must contain only string keys")
    missing = sorted(required - value.keys())
    if missing:
        raise SpirvFormatError(f"{where} is missing fields: {', '.join(missing)}")
    # Keep only the eight lexicographically smallest unknown keys, plus a count.
    # Avoid allocating a set and sorting a list proportional to external input.
    unexpected: list[str] = []
    unexpected_count = 0
    for key in value:
        if key in required or key in optional:
            continue
        unexpected_count += 1
        if len(unexpected) < 8 or key < unexpected[-1]:
            insort(unexpected, key)
            if len(unexpected) > 8:
                unexpected.pop()
    if unexpected:
        # Limit both the number of labels and each label before rendering it.
        labels = []
        for key in unexpected:
            prefix = key[:64]
            label = prefix if prefix and prefix.isprintable() else repr(prefix)
            if len(key) > 64:
                label += f"... ({len(key)} characters)"
            labels.append(label)
        if unexpected_count > 8:
            labels.append(f"... ({unexpected_count - 8} more fields)")
        raise SpirvFormatError(f"{where} has unexpected fields: {', '.join(labels)}")


def _string_list(value: object, where: str) -> list[str]:
    items = _require_list(value, where)
    result = [_require_string(item, f"{where}[{index}]") for index, item in enumerate(items)]
    # Keep the total number of distinct duplicates, but only the eight smallest
    # names for the diagnostic. Counter still needs space for distinct inputs.
    duplicates: list[str] = []
    duplicate_count = 0
    for name, count in Counter(result).items():
        if count < 2:
            continue
        duplicate_count += 1
        if len(duplicates) < 8 or name < duplicates[-1]:
            insort(duplicates, name)
            if len(duplicates) > 8:
                duplicates.pop()
    if duplicates:
        rendered = []
        for name in duplicates:
            prefix = name[:64]
            label = prefix if prefix.isprintable() else repr(prefix)
            if len(name) > 64:
                label += f"... ({len(name)} characters)"
            rendered.append(label)
        if duplicate_count > 8:
            rendered.append(f"... ({duplicate_count - 8} more values)")
        raise SpirvFormatError(f"{where} contains duplicates: {', '.join(rendered)}")
    return result


def _text_lines(value: object, where: str) -> list[str]:
    """Preserve notice text exactly, including intentional blank lines."""

    items = _require_list(value, where)
    if not all(isinstance(item, str) for item in items):
        raise SpirvFormatError(f"{where} must contain only strings")
    _require_unicode_scalars(items, where)
    return [str(item) for item in items]


def _ordered_string_list(value: object, where: str) -> list[str]:
    """Read an ordered string sequence in which repetition is meaningful."""

    items = _require_list(value, where)
    return [_require_string(item, f"{where}[{index}]") for index, item in enumerate(items)]


def _optional_string_list(value: dict[str, object], key: str, where: str) -> list[str]:
    if key not in value:
        return []
    return _string_list(value[key], f"{where}.{key}")


def _version(value: object, where: str) -> str:
    version = _require_string(value, where)
    if not _VERSION_RE.fullmatch(version):
        label = repr(version[:64])
        if len(version) > 64:
            label += f"... ({len(version)} characters)"
        raise SpirvFormatError(f"{where} has invalid SPIR-V version {label}")
    return version


def _optional_version(value: dict[str, object], key: str, where: str) -> str | None:
    if key not in value:
        return None
    return _version(value[key], f"{where}.{key}")


def _optional_bool(value: dict[str, object], key: str, where: str) -> bool:
    if key not in value:
        return False
    result = value[key]
    if not isinstance(result, bool):
        raise SpirvFormatError(f"{where}.{key} must be boolean")
    return result


def _numeric_enumerant(value: object, where: str) -> tuple[object, int]:
    if isinstance(value, bool):
        raise SpirvFormatError(f"{where} must be an integer or integer string")
    if isinstance(value, int):
        numeric = value
        raw: object = value
    elif isinstance(value, str):
        try:
            numeric = int(value, 0)
        except ValueError as error:
            label = repr(value[:64])
            if len(value) > 64:
                label += f"... ({len(value)} characters)"
            raise SpirvFormatError(f"{where} is not an integer literal: {label}") from error
        raw = value
    else:
        raise SpirvFormatError(f"{where} must be an integer or integer string")
    if numeric < 0 or numeric > 0xFFFFFFFF:
        raise SpirvFormatError(f"{where} is outside the 32-bit SPIR-V word range")
    return raw, numeric


def _normalize_descriptor(value: object, where: str) -> dict[str, object]:
    descriptor = _require_object(value, where)
    _check_keys(descriptor, {"kind"}, {"name", "quantifier"}, where)
    result: dict[str, object] = {"kind": _require_string(descriptor["kind"], f"{where}.kind")}
    if "name" in descriptor:
        result["name"] = _require_string(descriptor["name"], f"{where}.name")
    if "quantifier" in descriptor:
        quantifier = _require_string(descriptor["quantifier"], f"{where}.quantifier")
        if quantifier not in _QUANTIFIERS:
            raise SpirvFormatError(f"{where}.quantifier must be ? or *")
        result["quantifier"] = quantifier
    return result


def _normalize_descriptors(value: object, where: str) -> list[dict[str, object]]:
    return [
        _normalize_descriptor(item, f"{where}[{index}]")
        for index, item in enumerate(_require_list(value, where))
    ]


def _provenance(source: dict[str, object], pointer: str) -> dict[str, object]:
    return {
        "project": source["name"],
        "revision": source["revision"],
        "file": source["grammar_path"],
        "json_pointer": pointer,
    }


def _normalize_enumerant(
    value: object,
    kind: str,
    kind_index: int,
    enumerant_index: int,
    source: dict[str, object],
) -> dict[str, object]:
    where = f"operand_kinds[{kind_index}].enumerants[{enumerant_index}]"
    enumerant = _require_object(value, where)
    _check_keys(
        enumerant,
        {"enumerant", "value"},
        {
            "aliases",
            "parameters",
            "capabilities",
            "extensions",
            "version",
            "lastVersion",
            "provisional",
        },
        where,
    )
    name = _require_string(enumerant["enumerant"], f"{where}.enumerant")
    aliases = _optional_string_list(enumerant, "aliases", where)
    if name in aliases:
        rendered = _diagnostic_label(name)
        raise SpirvFormatError(f"{where}.aliases repeats canonical name {rendered}")
    raw_value, numeric_value = _numeric_enumerant(enumerant["value"], f"{where}.value")
    parameters = (
        _normalize_descriptors(enumerant["parameters"], f"{where}.parameters")
        if "parameters" in enumerant
        else []
    )
    return {
        "id": f"spirv:enumerant:{kind}:{numeric_value}",
        "state": "catalogued",
        "enumerant": name,
        "aliases": aliases,
        "value": raw_value,
        "numeric_value": numeric_value,
        "parameters": parameters,
        "capabilities": _optional_string_list(enumerant, "capabilities", where),
        "extensions": _optional_string_list(enumerant, "extensions", where),
        "version": _optional_version(enumerant, "version", where),
        "last_version": _optional_version(enumerant, "lastVersion", where),
        "provisional": _optional_bool(enumerant, "provisional", where),
        "provenance": _provenance(
            source, f"/operand_kinds/{kind_index}/enumerants/{enumerant_index}"
        ),
    }


def _normalize_operand_kind(
    value: object,
    kind_index: int,
    source: dict[str, object],
) -> dict[str, object]:
    where = f"operand_kinds[{kind_index}]"
    operand_kind = _require_object(value, where)
    _check_keys(
        operand_kind,
        {"category", "kind"},
        {"doc", "bases", "enumerants"},
        where,
    )
    category = _require_string(operand_kind["category"], f"{where}.category")
    if category not in _OPERAND_CATEGORIES:
        rendered = _diagnostic_label(category)
        raise SpirvFormatError(f"{where}.category is unknown: {rendered}")
    kind = _require_string(operand_kind["kind"], f"{where}.kind")
    bases = (
        _ordered_string_list(operand_kind["bases"], f"{where}.bases")
        if "bases" in operand_kind
        else []
    )
    raw_enumerants = operand_kind.get("enumerants", [])
    if category in {"BitEnum", "ValueEnum"} and "enumerants" not in operand_kind:
        raise SpirvFormatError(f"{where}: enumerated category requires enumerants")
    if category not in {"BitEnum", "ValueEnum"} and "enumerants" in operand_kind:
        raise SpirvFormatError(f"{where}: only enum categories may define enumerants")
    enumerants = [
        _normalize_enumerant(item, kind, kind_index, index, source)
        for index, item in enumerate(_require_list(raw_enumerants, f"{where}.enumerants"))
    ]
    doc = None
    if "doc" in operand_kind:
        doc = _require_string(operand_kind["doc"], f"{where}.doc")
    return {
        "id": f"spirv:operand-kind:{kind}",
        "state": "catalogued",
        "category": category,
        "kind": kind,
        "doc": doc,
        "bases": bases,
        "enumerants": sorted(
            enumerants,
            key=lambda item: (int(item["numeric_value"]), str(item["enumerant"])),
        ),
        "provenance": _provenance(source, f"/operand_kinds/{kind_index}"),
    }


def _normalize_instruction(
    value: object,
    instruction_index: int,
    source: dict[str, object],
) -> dict[str, object]:
    where = f"instructions[{instruction_index}]"
    instruction = _require_object(value, where)
    _check_keys(
        instruction,
        {"opname", "class", "opcode", "version"},
        {
            "aliases",
            "operands",
            "capabilities",
            "extensions",
            "lastVersion",
            "provisional",
        },
        where,
    )
    opname = _require_string(instruction["opname"], f"{where}.opname")
    aliases = _optional_string_list(instruction, "aliases", where)
    if opname in aliases:
        rendered = _diagnostic_label(opname)
        raise SpirvFormatError(f"{where}.aliases repeats canonical name {rendered}")
    opcode = _require_integer(instruction["opcode"], f"{where}.opcode", 0xFFFF)
    operands = (
        _normalize_descriptors(instruction["operands"], f"{where}.operands")
        if "operands" in instruction
        else []
    )
    return {
        "id": f"spirv:opcode:{opcode}",
        "state": "catalogued",
        "opname": opname,
        "aliases": aliases,
        "opcode": opcode,
        "class": _require_string(instruction["class"], f"{where}.class"),
        "operands": operands,
        "capabilities": _optional_string_list(instruction, "capabilities", where),
        "extensions": _optional_string_list(instruction, "extensions", where),
        "version": _version(instruction["version"], f"{where}.version"),
        "last_version": _optional_version(instruction, "lastVersion", where),
        "provisional": _optional_bool(instruction, "provisional", where),
        "provenance": _provenance(source, f"/instructions/{instruction_index}"),
    }


def _register_aliases(
    registry: dict[str, dict[str, object]],
    canonical: str,
    aliases: list[str],
    target: dict[str, object],
    where: str,
) -> None:
    for name in [canonical, *aliases]:
        previous = registry.get(name)
        if previous is not None:
            label = repr(name[:64])
            if len(name) > 64:
                label += f"... ({len(name)} characters)"
            raise SpirvFormatError(
                f"{_diagnostic_label(where, 128)}: name or alias {label} "
                f"collides with {_diagnostic_label(str(previous['id']))}"
            )
        registry[name] = target


def _validate_capabilities(values: list[str], capability_names: set[str], where: str) -> None:
    # Normalization has already rejected duplicate names in values.
    unknown: list[str] = []
    unknown_count = 0
    for name in values:
        if name in capability_names:
            continue
        unknown_count += 1
        if len(unknown) < 8 or name < unknown[-1]:
            insort(unknown, name)
            if len(unknown) > 8:
                unknown.pop()
    if not unknown:
        return

    rendered = [_diagnostic_label(name, 64) for name in unknown]
    if unknown_count > len(unknown):
        rendered.append(f"... ({unknown_count - len(unknown)} more values)")
    raise SpirvFormatError(f"{_diagnostic_label(where, 128)}: unknown capabilities: {', '.join(rendered)}")


def normalize_grammar(
    raw: object,
    source: dict[str, object],
    grammar_sha256: str,
) -> dict[str, object]:
    """Validate and normalize the complete core grammar inventory."""

    source = require_source_lock(source, Path("source lock"))
    if _require_string(grammar_sha256, "grammar SHA-256") != source["grammar_sha256"]:
        raise SpirvFormatError("grammar SHA-256 does not match source lock")
    grammar = _require_object(raw, "grammar")
    _check_keys(
        grammar,
        {
            "copyright",
            "magic_number",
            "major_version",
            "minor_version",
            "revision",
            "instruction_printing_class",
            "instructions",
            "operand_kinds",
        },
        set(),
        "grammar",
    )
    copyright_lines = _text_lines(grammar["copyright"], "grammar.copyright")
    magic_number, magic_number_numeric = _numeric_enumerant(
        grammar["magic_number"], "grammar.magic_number"
    )
    if magic_number_numeric != 0x07230203:
        raise SpirvFormatError("grammar.magic_number must equal 0x07230203")
    major_version = _require_integer(grammar["major_version"], "grammar.major_version", 255)
    minor_version = _require_integer(grammar["minor_version"], "grammar.minor_version", 255)
    revision = _require_integer(grammar["revision"], "grammar.revision", 0xFFFFFFFF)

    printing_classes: list[dict[str, str | None]] = []
    printing_tags: set[str] = set()
    for index, raw_class in enumerate(
        _require_list(grammar["instruction_printing_class"], "instruction_printing_class")
    ):
        where = f"instruction_printing_class[{index}]"
        item = _require_object(raw_class, where)
        _check_keys(item, {"tag"}, {"heading"}, where)
        tag = _require_string(item["tag"], f"{where}.tag")
        if tag in printing_tags:
            raise SpirvFormatError(f"{where}: duplicate printing-class tag {_diagnostic_label(tag)}")
        printing_tags.add(tag)
        heading = None
        if "heading" in item:
            heading = _require_string(item["heading"], f"{where}.heading")
        printing_classes.append({"tag": tag, "heading": heading})

    operand_kinds = [
        _normalize_operand_kind(item, index, source)
        for index, item in enumerate(_require_list(grammar["operand_kinds"], "operand_kinds"))
    ]
    kind_by_name: dict[str, dict[str, object]] = {}
    enumerant_name_index: dict[str, dict[str, object]] = {}
    capability_names: set[str] = set()
    for operand_kind in operand_kinds:
        kind = str(operand_kind["kind"])
        if kind in kind_by_name:
            raise SpirvFormatError(f"duplicate operand kind: {_diagnostic_label(kind)}")
        kind_by_name[kind] = operand_kind
        seen_values: set[int] = set()
        local_names: dict[str, dict[str, object]] = {}
        for enumerant in operand_kind["enumerants"]:  # type: ignore[union-attr]
            numeric_value = int(enumerant["numeric_value"])
            if numeric_value in seen_values:
                raise SpirvFormatError(
                    f"operand kind {_diagnostic_label(kind)} has duplicate numeric value {numeric_value}; use aliases"
                )
            seen_values.add(numeric_value)
            target = {
                "id": enumerant["id"],
                "kind": kind,
                "enumerant": enumerant["enumerant"],
                "numeric_value": numeric_value,
            }
            _register_aliases(
                local_names,
                str(enumerant["enumerant"]),
                list(enumerant["aliases"]),  # type: ignore[arg-type]
                target,
                f"operand kind {kind}",
            )
        # Capabilities come only from the exact Capability kind, not a dotted
        # prefix in the serialized name index.
        if kind == "Capability":
            capability_names.update(local_names)
        for name, target in local_names.items():
            key = f"{kind}.{name}"
            if key in enumerant_name_index:
                label = repr(key[:64])
                if len(key) > 64:
                    label += f"... ({len(key)} characters)"
                raise SpirvFormatError(f"duplicate qualified enumerant name: {label}")
            enumerant_name_index[key] = target

    instructions = [
        _normalize_instruction(item, index, source)
        for index, item in enumerate(_require_list(grammar["instructions"], "instructions"))
    ]
    opcode_index: dict[int, str] = {}
    instruction_name_index: dict[str, dict[str, object]] = {}
    for instruction in instructions:
        opcode = int(instruction["opcode"])
        if opcode in opcode_index:
            raise SpirvFormatError(
                f"duplicate opcode {opcode}: {_diagnostic_label(opcode_index[opcode])} "
                f"and {_diagnostic_label(str(instruction['opname']))}"
            )
        opcode_index[opcode] = str(instruction["opname"])
        target = {
            "id": instruction["id"],
            "opcode": opcode,
            "opname": instruction["opname"],
        }
        _register_aliases(
            instruction_name_index,
            str(instruction["opname"]),
            list(instruction["aliases"]),  # type: ignore[arg-type]
            target,
            f"opcode {opcode}",
        )
        if instruction["class"] not in printing_tags:
            raise SpirvFormatError(
                f"{_diagnostic_label(str(instruction['opname']))}: unknown printing class {_diagnostic_label(str(instruction['class']))}"
            )

    def validate_descriptor(descriptor: dict[str, object], where: str) -> None:
        kind = str(descriptor["kind"])
        if kind not in kind_by_name:
            raise SpirvFormatError(
                f"{_diagnostic_label(where, 128)}: unknown operand kind {_diagnostic_label(kind)}"
            )

    for operand_kind in operand_kinds:
        kind = str(operand_kind["kind"])
        for index, base in enumerate(operand_kind["bases"]):  # type: ignore[union-attr]
            if base not in kind_by_name:
                raise SpirvFormatError(
                    f"operand kind {_diagnostic_label(kind)}.bases[{index}]: unknown kind {_diagnostic_label(base)}"
                )
        for enumerant in operand_kind["enumerants"]:  # type: ignore[union-attr]
            for index, parameter in enumerate(enumerant["parameters"]):
                validate_descriptor(
                    parameter,
                    f"{kind}.{enumerant['enumerant']}.parameters[{index}]",
                )
    for instruction in instructions:
        for index, operand in enumerate(instruction["operands"]):  # type: ignore[union-attr]
            validate_descriptor(operand, f"{instruction['opname']}.operands[{index}]")

    if "Capability" not in kind_by_name:
        raise SpirvFormatError("operand kind Capability is required")

    def validate_capabilities(values: list[str], where: str) -> None:
        _validate_capabilities(values, capability_names, where)

    for instruction in instructions:
        validate_capabilities(
            list(instruction["capabilities"]),  # type: ignore[arg-type]
            f"{instruction['opname']}.capabilities",
        )
    for operand_kind in operand_kinds:
        for enumerant in operand_kind["enumerants"]:  # type: ignore[union-attr]
            validate_capabilities(
                list(enumerant["capabilities"]),  # type: ignore[arg-type]
                f"{operand_kind['kind']}.{enumerant['enumerant']}.capabilities",
            )

    instructions.sort(key=lambda item: (int(item["opcode"]), str(item["opname"])))
    operand_kinds.sort(key=lambda item: str(item["kind"]))
    class_counts = Counter(str(item["class"]) for item in instructions)
    version_counts = Counter(str(item["version"]) for item in instructions)
    capabilities = sorted(
        {
            capability
            for instruction in instructions
            for capability in instruction["capabilities"]  # type: ignore[union-attr]
        }
    )
    extensions = sorted(
        {
            extension
            for instruction in instructions
            for extension in instruction["extensions"]  # type: ignore[union-attr]
        }
    )
    enumerants = [
        enumerant
        for operand_kind in operand_kinds
        for enumerant in operand_kind["enumerants"]  # type: ignore[union-attr]
    ]
    statistics = {
        "instructions": len(instructions),
        "instruction_alias_names": sum(len(item["aliases"]) for item in instructions),
        "instruction_classes": dict(sorted(class_counts.items())),
        "instruction_versions": dict(sorted(version_counts.items())),
        "provisional_instructions": sum(bool(item["provisional"]) for item in instructions),
        "operand_kinds": len(operand_kinds),
        "operand_descriptors": sum(len(item["operands"]) for item in instructions),
        "enumerants": len(enumerants),
        "enumerant_alias_names": sum(len(item["aliases"]) for item in enumerants),
        "distinct_instruction_capabilities": len(capabilities),
        "distinct_instruction_extensions": len(extensions),
    }
    normalized_source = dict(source)
    normalized_source["grammar_sha256"] = grammar_sha256
    return {
        "schema_version": SCHEMA_VERSION,
        "architecture": "spirv",
        "catalog_state": "catalogued",
        "scope": "core-grammar",
        "source": normalized_source,
        "grammar": {
            "copyright": copyright_lines,
            "magic_number": magic_number,
            "magic_number_numeric": magic_number_numeric,
            "major_version": major_version,
            "minor_version": minor_version,
            "revision": revision,
            "instruction_printing_class": printing_classes,
        },
        "statistics": statistics,
        "capabilities": capabilities,
        "extensions": extensions,
        "instruction_name_index": dict(sorted(instruction_name_index.items())),
        "enumerant_name_index": dict(sorted(enumerant_name_index.items())),
        "instructions": instructions,
        "operand_kinds": operand_kinds,
    }


def require_source_lock(value: object, path: Path) -> dict[str, object]:
    lock = _require_object(value, str(path))
    _check_keys(
        lock,
        {"name", "url", "revision", "license", "grammar_path", "grammar_sha256"},
        set(),
        str(path),
    )
    name = lock["name"]
    if not isinstance(name, str) or not name:
        raise SpirvFormatError(f"{path}.name must be a non-empty string")
    if name != "khronos-spirv-headers":
        # Bound rendering before repr expands nonprintable code points.
        label = repr(name[:64])
        if len(name) > 64:
            label += f"... ({len(name)} characters)"
        raise SpirvFormatError(f"{path}: unsupported source name {label}")
    if lock.get("license") != "MIT":
        raise SpirvFormatError(f"{path}: expected Khronos SPIRV-Headers MIT license")
    revision = _require_string(lock["revision"], f"{path}.revision")
    if not _HEX_SHA_RE.fullmatch(revision):
        raise SpirvFormatError(f"{path}.revision must be a lowercase 40-digit Git SHA")
    digest = _require_string(lock["grammar_sha256"], f"{path}.grammar_sha256")
    if not _HEX_DIGEST_RE.fullmatch(digest):
        raise SpirvFormatError(f"{path}.grammar_sha256 must be a lowercase SHA-256")
    grammar_path = _require_string(lock["grammar_path"], f"{path}.grammar_path")
    pure_path = PurePosixPath(grammar_path)
    if pure_path.is_absolute() or ".." in pure_path.parts:
        raise SpirvFormatError(f"{path}.grammar_path must be a safe relative path")
    if grammar_path != GRAMMAR_RELATIVE_PATH:
        raise SpirvFormatError(
            f"{path}.grammar_path must select the unified core grammar, not an extended set"
        )
    _require_string(lock["url"], f"{path}.url")
    _require_unicode_scalars(lock, str(path))
    return dict(lock)


def build_catalog(headers_root: Path, source: dict[str, object]) -> dict[str, object]:
    source = require_source_lock(source, Path("source lock"))
    grammar_path = headers_root.joinpath(*PurePosixPath(str(source["grammar_path"])).parts)
    if not grammar_path.is_file():
        raise SpirvFormatError(f"SPIR-V core grammar not found: {grammar_path}")
    data = _read_json_bytes(grammar_path)
    actual_digest = hashlib.sha256(data).hexdigest()
    expected_digest = str(source["grammar_sha256"])
    if actual_digest != expected_digest:
        raise SpirvFormatError(
            f"grammar SHA-256 mismatch: lock has {expected_digest}, file has {actual_digest}"
        )
    raw = parse_json_bytes(data, str(grammar_path))
    return normalize_grammar(raw, source, actual_digest)


def canonical_json_bytes(value: object) -> bytes:
    return (
        json.dumps(value, ensure_ascii=False, indent=2, sort_keys=True) + "\n"
    ).encode("utf-8")
