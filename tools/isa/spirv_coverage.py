#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate SPIR-V support evidence and render a compact inventory summary."""

from __future__ import annotations

import argparse
import os
import stat
from bisect import insort
from collections import Counter
from pathlib import Path
import sys

try:
    from .spirv_model import SpirvFormatError, _diagnostic_label, _require_string, _version, load_json, require_source_lock
except ImportError:  # Direct execution: python tools/isa/spirv_coverage.py
    from spirv_model import SpirvFormatError, _diagnostic_label, _require_string, _version, load_json, require_source_lock  # type: ignore[no-redef]


STAGES = ("decode", "validation", "semantics", "translation", "verification")
STATES = (
    "missing",
    "partial",
    "implemented_unverified",
    "verified",
    "unsupported_by_design",
)
_IMPLEMENTED_STATES = {"partial", "implemented_unverified", "verified"}


def _object(value: object, where: str) -> dict[str, object]:
    if not isinstance(value, dict):
        raise SpirvFormatError(f"{where} must be a JSON object")
    return value


def _evidence(value: object, where: str, repo_root: Path) -> list[str]:
    if not isinstance(value, list) or not all(
        isinstance(item, str) and item.strip() for item in value
    ):
        raise SpirvFormatError(f"{where}.evidence must be a list of non-empty strings")
    result = [str(item).strip() for item in value]
    for item in result:
        kind, separator, detail = item.partition(":")
        if not separator or kind not in {"test", "code", "command", "hardware", "external"}:
            raise SpirvFormatError(
                f"{where}: evidence must start with test:, code:, command:, hardware:, or external:"
            )
        if not detail.strip():
            raise SpirvFormatError(f"{where}: evidence detail must not be empty")
        if kind in {"test", "code"}:
            relative = detail.split("::", 1)[0]
            if not relative or Path(relative).is_absolute():
                raise SpirvFormatError(f"{where}: evidence path does not exist: {_diagnostic_label(relative)}")
            try:
                candidate = (repo_root / relative).resolve()
            except (OSError, ValueError, RuntimeError) as error:
                raise SpirvFormatError(
                    f"{where}: evidence path cannot be resolved: {_diagnostic_label(relative)}"
                ) from error
            try:
                candidate.relative_to(repo_root)
            except ValueError as error:
                raise SpirvFormatError(
                    f"{where}: evidence path escapes the repository: {_diagnostic_label(relative)}"
                ) from error
            try:
                is_file = candidate.is_file()
            except (OSError, ValueError, RuntimeError) as error:
                raise SpirvFormatError(
                    f"{where}: evidence path cannot be resolved: {_diagnostic_label(relative)}"
                ) from error
            if not is_file:
                raise SpirvFormatError(f"{where}: evidence path does not exist: {_diagnostic_label(relative)}")
    return result


def _reject_unknown_instruction_ids(claims: dict[str, object], instructions: dict[str, dict[str, object]]) -> None:
    # Keep only the eight smallest labels; count all unknown IDs without copying the input.
    unknown: list[str] = []
    count = 0
    for instruction_id in claims:
        if not isinstance(instruction_id, str):
            raise SpirvFormatError("support.forms must contain only string instruction IDs")
        if instruction_id in instructions:
            continue
        count += 1
        if len(unknown) < 8 or instruction_id < unknown[-1]:
            insort(unknown, instruction_id)
            if len(unknown) > 8:
                unknown.pop()
    if count:
        labels = [_diagnostic_label(instruction_id) for instruction_id in unknown]
        if count > 8:
            labels.append(f"... ({count - 8} more IDs)")
        raise SpirvFormatError(f"support overlay references unknown instruction IDs: {', '.join(labels)}")


def _reject_unexpected_fields(value: dict[str, object], allowed: set[str], where: str, prefix: str) -> None:
    if any(not isinstance(key, str) for key in value):
        raise SpirvFormatError(f"{where} must contain only string keys")
    unexpected: list[str] = []
    count = 0
    for key in value:
        if key in allowed:
            continue
        count += 1
        if len(unexpected) < 8 or key < unexpected[-1]:
            insort(unexpected, key)
            if len(unexpected) > 8:
                unexpected.pop()
    if count:
        labels = [_diagnostic_label(key) if key else repr(key) for key in unexpected]
        if count > 8:
            labels.append(f"... ({count - 8} more fields)")
        raise SpirvFormatError(prefix + ", ".join(labels))


def validate_support(
    catalog: dict[str, object],
    support: dict[str, object],
    repo_root: Path,
) -> dict[str, Counter[str]]:
    if type(catalog.get("schema_version")) is not int or catalog.get("schema_version") != 1 or catalog.get("architecture") != "spirv":
        raise SpirvFormatError("catalog must use SPIR-V schema version 1")
    if catalog.get("catalog_state") != "catalogued":
        raise SpirvFormatError("SPIR-V catalog must remain in the catalogued state")
    if type(support.get("schema_version")) is not int or support.get("schema_version") != 1 or support.get("architecture") != "spirv":
        raise SpirvFormatError("support overlay must use SPIR-V schema version 1")
    allowed_top = {"schema_version", "architecture", "catalog_source", "forms", "notes"}
    _reject_unexpected_fields(support, allowed_top, "support overlay", "support overlay has unexpected fields: ")
    notes = support.get("notes", [])
    if not isinstance(notes, list) or not all(
        isinstance(note, str) and note.strip() for note in notes
    ):
        raise SpirvFormatError("support.notes must be a list of non-empty strings")
    catalog_source = require_source_lock(catalog.get("source"), Path("catalog.source"))
    support_source = _object(support.get("catalog_source"), "support.catalog_source")
    if set(support_source) != {"name", "revision", "grammar_sha256"}:
        raise SpirvFormatError(
            "support.catalog_source must contain only name, revision, and grammar_sha256"
        )
    for key in ("name", "revision", "grammar_sha256"):
        if support_source.get(key) != catalog_source.get(key):
            raise SpirvFormatError(f"support catalog_source.{key} does not match catalog")

    raw_instructions = catalog.get("instructions")
    if not isinstance(raw_instructions, list):
        raise SpirvFormatError("catalog.instructions must be an array")
    instructions: dict[str, dict[str, object]] = {}
    for index, value in enumerate(raw_instructions):
        instruction = _object(value, f"catalog.instructions[{index}]")
        instruction_id = instruction.get("id")
        if not isinstance(instruction_id, str):
            raise SpirvFormatError(f"invalid instruction ID: expected string, got {type(instruction_id).__name__}")
        if instruction_id in instructions:
            raise SpirvFormatError(f"duplicate instruction ID {instruction_id!r}")
        opcode = instruction.get("opcode")
        if type(opcode) is not int or not 0 <= opcode <= 0xFFFF:
            raise SpirvFormatError(f"catalog.instructions[{index}].opcode must be a 16-bit unsigned integer")
        if instruction_id != f"spirv:opcode:{opcode}":
            raise SpirvFormatError(f"catalog.instructions[{index}].id does not match opcode")
        if instruction.get("state") != "catalogued":
            raise SpirvFormatError(f"{instruction_id}: imported instruction must be catalogued")
        instructions[instruction_id] = instruction

    claims = _object(support.get("forms"), "support.forms")
    _reject_unknown_instruction_ids(claims, instructions)
    counts = {stage: Counter({"missing": len(instructions)}) for stage in STAGES}
    for instruction_id, raw_claim in sorted(claims.items()):
        claim = _object(raw_claim, f"support.forms.{instruction_id}")
        _reject_unexpected_fields(claim, set(STAGES) | {"comment"}, instruction_id,
                                  f"{instruction_id}: unexpected support fields: ")
        absent = [stage for stage in STAGES if stage not in claim]
        if absent:
            raise SpirvFormatError(f"{instruction_id}: missing stages: {', '.join(absent)}")
        states: dict[str, str] = {}
        for stage in STAGES:
            stage_claim = _object(claim[stage], f"{instruction_id}.{stage}")
            _reject_unexpected_fields(stage_claim, {"state", "evidence", "rationale"},
                                      f"{instruction_id}.{stage}", f"{instruction_id}.{stage}: unexpected fields: ")
            state = stage_claim.get("state")
            if not isinstance(state, str) or state not in STATES:
                if isinstance(state, str):
                    label = repr(state[:64])
                    if len(state) > 64:
                        label += f"... ({len(state)} characters)"
                else:
                    # Do not stringify arbitrary JSON containers or numeric values.
                    label = f"<{type(state).__name__}>"
                raise SpirvFormatError(f"{instruction_id}.{stage}: invalid state {label}")
            evidence = _evidence(
                stage_claim.get("evidence"), f"{instruction_id}.{stage}", repo_root
            )
            rationale = stage_claim.get("rationale")
            if rationale is not None and (not isinstance(rationale, str) or not rationale.strip()):
                raise SpirvFormatError(
                    f"{instruction_id}.{stage}.rationale must be non-empty text"
                )
            if state in _IMPLEMENTED_STATES and not evidence:
                raise SpirvFormatError(f"{instruction_id}.{stage}: {state} requires evidence")
            if state == "verified" and not any(
                item.startswith(("test:", "hardware:")) for item in evidence
            ):
                raise SpirvFormatError(
                    f"{instruction_id}.{stage}: verified requires test: or hardware: evidence"
                )
            if state == "missing" and evidence:
                raise SpirvFormatError(
                    f"{instruction_id}.{stage}: missing state cannot claim evidence"
                )
            if state == "unsupported_by_design" and not rationale:
                raise SpirvFormatError(
                    f"{instruction_id}.{stage}: unsupported_by_design requires a rationale"
                )
            states[stage] = str(state)
            counts[stage]["missing"] -= 1
            counts[stage][str(state)] += 1
        if states["validation"] in _IMPLEMENTED_STATES and states["decode"] not in _IMPLEMENTED_STATES:
            raise SpirvFormatError(
                f"{instruction_id}: validation cannot be implemented without decoding"
            )
        if states["translation"] in _IMPLEMENTED_STATES and any(
            states[stage] not in _IMPLEMENTED_STATES
            for stage in ("decode", "validation", "semantics")
        ):
            raise SpirvFormatError(
                f"{instruction_id}: translation requires decode, validation, and semantics"
            )
        if states["verification"] == "verified" and any(
            states[stage] != "verified" for stage in STAGES[:-1]
        ):
            raise SpirvFormatError(
                f"{instruction_id}: full verification requires every preceding stage to be verified"
            )
    return counts


def _summary_count(value: object, where: str) -> int:
    if type(value) is not int or value < 0:
        raise SpirvFormatError(f"{where} counts must be non-negative integers")
    return value


def _check_stage_count_identity(support, counts, instruction_count):
    # Bind the rendered totals to the already validated overlay without repeating I/O.
    claims = _object(support.get("forms"), "support.forms")
    expected = {stage: Counter({"missing": instruction_count}) for stage in STAGES}
    for raw_claim in claims.values():
        claim = _object(raw_claim, "support form")
        for stage in STAGES:
            state = _object(claim.get(stage), f"support form {stage}").get("state")
            if not isinstance(state, str) or state not in STATES:
                raise SpirvFormatError(f"support form {stage} has invalid state")
            expected[stage]["missing"] -= 1
            expected[stage][state] += 1
    for stage in STAGES:
        if any(counts[stage].get(state, 0) != expected[stage][state] for state in STATES):
            raise SpirvFormatError(f"coverage {stage} counts must match support forms")


def render_summary(
    catalog: dict[str, object],
    support: dict[str, object],
    counts: dict[str, Counter[str]],
) -> str:
    source = _object(catalog["source"], "catalog.source")
    grammar = _object(catalog["grammar"], "catalog.grammar")
    statistics = _object(catalog.get("statistics"), "catalog.statistics")
    for key in (
        "instructions", "instruction_alias_names", "operand_descriptors",
        "operand_kinds", "enumerants", "enumerant_alias_names",
        "provisional_instructions", "distinct_instruction_capabilities",
        "distinct_instruction_extensions",
    ):
        _summary_count(statistics.get(key), f"statistics.{key}")
    classes = _object(statistics.get("instruction_classes"), "statistics.instruction_classes")
    versions = _object(statistics.get("instruction_versions"), "statistics.instruction_versions")
    top_classes = sorted(
        ((str(name), _summary_count(count, "statistics.instruction_classes")) for name, count in classes.items()),
        key=lambda item: (-item[1], item[0]),
    )
    version_counts = [(version, _summary_count(count, "statistics.instruction_versions"))
                      for version, count in versions.items()]
    instruction_count = statistics['instructions']
    for field, distribution in (("instruction_classes", top_classes), ("instruction_versions", version_counts)):
        if sum(count for _, count in distribution) != instruction_count:
            raise SpirvFormatError(f"statistics.{field} total must match statistics.instructions")
    if set(counts) != set(STAGES):
        raise SpirvFormatError("coverage must contain exactly the implementation stages")
    for stage in STAGES:
        row = _object(counts[stage], f"coverage {stage}")
        if any(state not in STATES for state in row):
            raise SpirvFormatError(f"coverage {stage} contains unknown states")
        for count in row.values():
            _summary_count(count, f"coverage {stage}")
        if sum(row.values()) != instruction_count:
            raise SpirvFormatError(f"coverage {stage} total must match statistics.instructions")
    raw_instructions = catalog.get("instructions")
    if not isinstance(raw_instructions, list):
        raise SpirvFormatError("catalog.instructions must be an array")
    for field, key, distribution, normalize in (
        ("instruction_classes", "class", classes, _require_string),
        ("instruction_versions", "version", versions, _version),
    ):
        expected = Counter()
        for index, value in enumerate(raw_instructions):
            where = f"catalog.instructions[{index}]"
            item = _object(value, where)
            expected[normalize(item.get(key), f"{where}.{key}")] += 1
        if dict(distribution) != dict(expected):
            raise SpirvFormatError(f"statistics.{field} must match catalog instructions")
    _check_stage_count_identity(support, counts, instruction_count)
    lines = [
        "# Generated SPIR-V core grammar inventory and coverage",
        "",
        "> Generated by `tools/isa/spirv_coverage.py`. Do not edit by hand.",
        "",
        "The Khronos core JSON grammar is imported as syntax and inventory metadata only. An opcode being catalogued does not imply shader validation, executable semantics, translation, or GPU execution support.",
        "",
        "## Pinned source",
        "",
        "| Field | Value |",
        "|---|---|",
        f"| Project | {source['name']} |",
        f"| Git revision | `{source['revision']}` |",
        f"| Grammar SHA-256 | `{source['grammar_sha256']}` |",
        f"| License | {source['license']} |",
        f"| Grammar version | {grammar['major_version']}.{grammar['minor_version']}.{grammar['revision']} |",
        f"| Scope | {catalog['scope']} |",
        "",
        "## Inventory",
        "",
        "| Metric | Count |",
        "|---|---:|",
        f"| Instructions/opcodes | {statistics['instructions']} |",
        f"| Instruction alias names | {statistics['instruction_alias_names']} |",
        f"| Operand descriptors | {statistics['operand_descriptors']} |",
        f"| Operand kinds | {statistics['operand_kinds']} |",
        f"| Operand enumerants | {statistics['enumerants']} |",
        f"| Enumerant alias names | {statistics['enumerant_alias_names']} |",
        f"| Provisional instructions | {statistics['provisional_instructions']} |",
        f"| Distinct referenced capabilities | {statistics['distinct_instruction_capabilities']} |",
        f"| Distinct referenced extensions | {statistics['distinct_instruction_extensions']} |",
        "",
        "Alias names resolve to the same stable `spirv:opcode:<number>` or enumerant ID as their canonical name; they are not counted as separate instructions or numeric values.",
        "",
        "## Evidence-backed implementation stages",
        "",
        "Unlisted instructions are `missing`. Claims are keyed by numeric opcode ID and never inferred from instruction class, capability, extension, version, or alias.",
        "",
        "| Stage | Missing | Partial | Implemented, unverified | Verified | Unsupported by design |",
        "|---|---:|---:|---:|---:|---:|",
    ]
    for stage in STAGES:
        label = "Full verification" if stage == "verification" else stage.capitalize()
        row = counts[stage]
        lines.append(
            f"| {label} | {row.get('missing', 0)} | {row.get('partial', 0)} | "
            f"{row.get('implemented_unverified', 0)} | {row.get('verified', 0)} | "
            f"{row.get('unsupported_by_design', 0)} |"
        )
    lines.extend(
        [
            "",
            "## Declared core versions",
            "",
            "`None` is Khronos grammar metadata for instructions without a core-version assignment; it is not interpreted as executable support.",
            "",
            "| Version field | Instructions |",
            "|---|---:|",
        ]
    )
    for version, count in sorted(version_counts, key=lambda item: str(item[0])):
        lines.append(f"| {version} | {count} |")
    lines.extend(
        [
            "",
            "## Largest instruction classes",
            "",
            "| Printing class | Instructions |",
            "|---|---:|",
        ]
    )
    for name, count in top_classes[:12]:
        lines.append(f"| {name} | {count} |")
    remainder = sum(count for _, count in top_classes[12:])
    if remainder:
        lines.append(f"| Other classes | {remainder} |")
    lines.extend(
        [
            "",
            "## Interpretation",
            "",
            "- `catalogued` means the pinned JSON record was structurally imported and cross-checked.",
            "- The importer preserves operands, enumerants, aliases, versions, capabilities, extensions, provisional markers, and JSON-pointer provenance.",
            "- The grammar describes binary syntax; shader behavior and equivalence must come from separate semantic implementations and tests.",
        ]
    )
    notes = support.get("notes", [])
    if isinstance(notes, list):
        for note in notes:
            if isinstance(note, str) and note.strip():
                lines.append(f"- {note.strip()}")
    return "\n".join(lines) + "\n"


def make_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--catalog", required=True, type=Path)
    parser.add_argument("--support", required=True, type=Path)
    parser.add_argument("--repo-root", type=Path)
    destination = parser.add_mutually_exclusive_group(required=True)
    destination.add_argument("--output", type=Path)
    destination.add_argument("--check", type=Path)
    return parser


def reject_output_alias(target: Path, inputs: tuple[Path, ...]) -> None:
    try:
        resolved_target = target.resolve()
    except (OSError, ValueError, RuntimeError) as error:
        raise SpirvFormatError("SPIR-V coverage output path cannot be resolved") from error
    for source in inputs:
        try:
            resolved_source = source.resolve()
        except (OSError, ValueError, RuntimeError) as error:
            raise SpirvFormatError("SPIR-V coverage input path cannot be resolved") from error
        try:
            aliases = resolved_target == resolved_source or (target.exists() and target.samefile(source))
        except (OSError, ValueError, RuntimeError) as error:
            raise SpirvFormatError("SPIR-V coverage output/input identity cannot be checked") from error
        if aliases:
            raise SpirvFormatError(f"SPIR-V coverage output aliases input: {source}")


def summary_matches(target: Path, rendered: bytes) -> bool:
    # Bound comparison by the generated summary, not the existing file's size.
    # Nonblocking open also avoids hanging on a FIFO substituted after is_file().
    def opener(path, flags):
        return os.open(path, flags | getattr(os, "O_NONBLOCK", 0))

    def snapshot(info):
        return (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns)

    with open(target, "rb", opener=opener) as stream:
        current = os.fstat(stream.fileno())
        if not stat.S_ISREG(current.st_mode) or current.st_size != len(rendered):
            return False
        if stream.read(len(rendered) + 1) != rendered:
            return False
        after = os.fstat(stream.fileno())
        if not stat.S_ISREG(after.st_mode) or snapshot(after) != snapshot(current):
            return False
        # Check the name still refers to the same stable file. Follow regular
        # symlinks as before; a vanished or replaced target is stale evidence.
        try:
            named = target.stat()
        except FileNotFoundError:
            return False
        return stat.S_ISREG(named.st_mode) and snapshot(named) == snapshot(after)


def main(argv: list[str] | None = None) -> int:
    args = make_parser().parse_args(argv)
    try:
        catalog = _object(load_json(args.catalog), "catalog")
        support = _object(load_json(args.support), "support")
        try:
            repo_root = (args.repo_root if args.repo_root is not None else Path.cwd()).resolve()
        except (OSError, ValueError, RuntimeError) as error:
            raise SpirvFormatError("SPIR-V coverage repository root cannot be resolved") from error
        counts = validate_support(catalog, support, repo_root)
        rendered = render_summary(catalog, support, counts).encode("utf-8")
        target = args.check or args.output
        assert target is not None
        if args.check:
            if not target.is_file() or not summary_matches(target, rendered):
                raise SpirvFormatError(f"SPIR-V coverage summary is stale: regenerate {target}")
        else:
            # Refuse special files and dangling links before alias resolution or writes.
            if (target.exists() or target.is_symlink()) and not target.is_file():
                raise SpirvFormatError("SPIR-V coverage output must be a regular file")
            reject_output_alias(target, (args.catalog, args.support))
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(rendered)
    except (SpirvFormatError, KeyError, TypeError, ValueError, OSError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    print(f"Validated {len(support['forms'])} evidence-backed SPIR-V claims.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
